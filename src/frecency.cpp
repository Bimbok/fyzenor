#include "frecency.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>
#include <thread>

namespace {

std::string toLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string basenameOf(const std::string& path) {
  return fs::path(path).filename().string();
}

} // namespace

FrecencyStore::FrecencyStore(const fs::path& storePath, bool preferZoxide)
    : storePath_(storePath.empty() ? defaultStorePath() : storePath) {
  useZoxide_ = preferZoxide && isCommandAvailable("zoxide");
  if (!useZoxide_)
    load();
}

uint64_t FrecencyStore::now() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

fs::path FrecencyStore::defaultStorePath() {
  const char* dataHome = std::getenv("XDG_DATA_HOME");
  fs::path base;
  if (dataHome && *dataHome) {
    base = fs::path(dataHome);
  } else {
    const char* home = std::getenv("HOME");
    base = home ? fs::path(home) / ".local" / "share" : fs::temp_directory_path();
  }
  return base / "fyzenor" / "frecency";
}

double FrecencyStore::computeScore(double rank, uint64_t lastAccess, uint64_t now) {
  uint64_t age = (now > lastAccess) ? (now - lastAccess) : 0;
  if (age < 3600)
    return rank * 4.0;
  if (age < 24 * 3600)
    return rank * 2.0;
  if (age < 7 * 24 * 3600)
    return rank * 0.5;
  return rank * 0.25;
}

std::vector<std::string> FrecencyStore::splitTerms(const std::string& query) {
  std::vector<std::string> terms;
  std::istringstream ss(query);
  std::string term;
  while (ss >> term) {
    terms.push_back(toLower(term));
  }
  return terms;
}

bool FrecencyStore::matches(const std::string& path, const std::vector<std::string>& terms) {
  if (terms.empty())
    return true;

  std::string lowerPath = toLower(path);
  size_t searchFrom = 0;
  for (const auto& term : terms) {
    size_t pos = lowerPath.find(term, searchFrom);
    if (pos == std::string::npos)
      return false;
    searchFrom = pos + term.size();
  }

  // The final component of the last term must match the last path component,
  // so "bar" matches /foo/bar but not /bar/foo.
  std::string lastTerm = terms.back();
  std::string lastComponent = basenameOf(lastTerm);
  if (lastComponent.empty())
    lastComponent = lastTerm;
  std::string pathBase = toLower(basenameOf(path));
  return pathBase.find(lastComponent) != std::string::npos;
}

void FrecencyStore::add(const fs::path& dir) {
  if (dir.empty())
    return;
  std::error_code ec;
  if (!fs::is_directory(dir, ec) || ec)
    return;

  std::string path = dir.lexically_normal().string();
  if (path.empty())
    return;

  if (useZoxide_) {
    // Fire and forget: never block navigation on a subprocess.
    std::thread([path]() {
      std::string cmd = "zoxide add -- " + escapeShellArg(path) + " >/dev/null 2>&1 < /dev/null";
      int res = std::system(cmd.c_str());
      (void)res;
    }).detach();
    return;
  }

  uint64_t ts = now();
  auto& entry = entries_[path];
  if (entry.path.empty()) {
    entry.path = path;
    entry.rank = 1.0;
  } else {
    entry.rank += 1.0;
  }
  entry.lastAccess = ts;
  dirty_ = true;
  age();
}

std::map<std::string, FrecencyEntry> FrecencyStore::readFile(const fs::path& file) {
  std::map<std::string, FrecencyEntry> result;
  std::ifstream in(file);
  if (!in.is_open())
    return result;

  std::string line;
  while (std::getline(in, line)) {
    if (line.empty())
      continue;
    size_t t1 = line.find('\t');
    size_t t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
    if (t1 == std::string::npos || t2 == std::string::npos)
      continue;
    try {
      FrecencyEntry entry;
      entry.rank = std::stod(line.substr(0, t1));
      entry.lastAccess = std::stoull(line.substr(t1 + 1, t2 - t1 - 1));
      entry.path = line.substr(t2 + 1);
      if (entry.path.empty() || entry.rank <= 0.0)
        continue;
      auto it = result.find(entry.path);
      if (it == result.end()) {
        result.emplace(entry.path, entry);
      } else {
        it->second.rank = std::max(it->second.rank, entry.rank);
        it->second.lastAccess = std::max(it->second.lastAccess, entry.lastAccess);
      }
    } catch (...) {
    }
  }
  return result;
}

void FrecencyStore::load() {
  entries_ = readFile(storePath_);

  // Lazily prune entries whose directory vanished long ago.
  uint64_t ts = now();
  for (auto it = entries_.begin(); it != entries_.end();) {
    const FrecencyEntry& entry = it->second;
    bool stale = ts > entry.lastAccess && (ts - entry.lastAccess) > PRUNE_AFTER_SECS;
    if (stale) {
      std::error_code ec;
      if (!fs::is_directory(entry.path, ec)) {
        it = entries_.erase(it);
        continue;
      }
    }
    ++it;
  }
  age();
}

void FrecencyStore::age() {
  double total = 0.0;
  for (const auto& kv : entries_)
    total += kv.second.rank;
  if (total <= MAX_AGE)
    return;

  // Scale all ranks so the total becomes ~90% of the budget, then drop the
  // entries that faded below 1.0 (same policy as zoxide).
  double factor = (0.9 * MAX_AGE) / total;
  for (auto it = entries_.begin(); it != entries_.end();) {
    it->second.rank *= factor;
    if (it->second.rank < 1.0) {
      it = entries_.erase(it);
    } else {
      ++it;
    }
  }
  dirty_ = true;
}

std::vector<FrecencyEntry> FrecencyStore::rankedLocal() {
  std::vector<FrecencyEntry> result;
  result.reserve(entries_.size());
  uint64_t ts = now();
  for (const auto& kv : entries_) {
    FrecencyEntry entry = kv.second;
    entry.score = computeScore(entry.rank, entry.lastAccess, ts);
    result.push_back(std::move(entry));
  }
  std::sort(result.begin(), result.end(), [](const FrecencyEntry& a, const FrecencyEntry& b) {
    if (a.score != b.score)
      return a.score > b.score;
    return a.path < b.path;
  });
  return result;
}

std::vector<FrecencyEntry> FrecencyStore::rankedZoxide() const {
  std::vector<FrecencyEntry> result;
  FILE* pipe = popen("zoxide query --list --score 2>/dev/null", "r");
  if (!pipe)
    return result;

  char buf[4096];
  while (fgets(buf, sizeof(buf), pipe)) {
    std::string line(buf);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
      line.pop_back();
    if (line.empty())
      continue;

    // Format produced by zoxide: "<score> <path>" (score is right-aligned).
    size_t start = line.find_first_not_of(' ');
    if (start == std::string::npos)
      continue;
    size_t split = line.find(' ', start);
    if (split == std::string::npos)
      continue;
    try {
      FrecencyEntry entry;
      entry.score = std::stod(line.substr(start, split - start));
      entry.path = line.substr(split + 1);
      if (entry.path.empty())
        continue;
      result.push_back(std::move(entry));
    } catch (...) {
    }
  }
  pclose(pipe);
  return result; // zoxide already sorted by descending score
}

std::vector<FrecencyEntry> FrecencyStore::ranked() {
  return useZoxide_ ? rankedZoxide() : rankedLocal();
}

void FrecencyStore::save() {
  if (useZoxide_ || !dirty_)
    return;

  // Merge with whatever is on disk so concurrently running instances do not
  // wipe each other's history.
  auto disk = readFile(storePath_);
  for (const auto& kv : entries_) {
    auto it = disk.find(kv.first);
    if (it == disk.end()) {
      disk.emplace(kv.first, kv.second);
    } else {
      if (kv.second.lastAccess >= it->second.lastAccess) {
        it->second.rank = std::max(it->second.rank, kv.second.rank);
        it->second.lastAccess = kv.second.lastAccess;
      }
    }
  }
  entries_ = std::move(disk);
  age();

  std::error_code ec;
  fs::create_directories(storePath_.parent_path(), ec);

  fs::path tmp = storePath_;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out.is_open())
      return;
    for (const auto& kv : entries_) {
      const FrecencyEntry& e = kv.second;
      out << e.rank << '\t' << e.lastAccess << '\t' << e.path << '\n';
    }
    out.flush();
    if (!out.good())
      return;
  }
  fs::rename(tmp, storePath_, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return;
  }
  dirty_ = false;
}
