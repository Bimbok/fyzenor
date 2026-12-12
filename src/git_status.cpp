#include "git_status.h"

#include <sstream>

namespace {

int extractCount(const std::string& text, const std::string& keyword) {
  size_t pos = text.find(keyword);
  if (pos == std::string::npos)
    return 0;
  pos += keyword.size();
  while (pos < text.size() && text[pos] == ' ')
    ++pos;
  try {
    return std::stoi(text.substr(pos));
  } catch (...) {
    return 0;
  }
}

void parseBranchHeader(const std::string& header, GitRepoStatus& status) {
  status.isRepo = true;

  const std::string noCommits = "No commits yet on ";
  if (header.rfind(noCommits, 0) == 0) {
    status.branch = header.substr(noCommits.size());
  } else if (header.rfind("HEAD (no branch)", 0) == 0) {
    status.branch = "detached";
  } else {
    size_t end = header.find("...");
    if (end == std::string::npos)
      end = header.find(' ');
    status.branch = header.substr(0, end);
    if (status.branch == "HEAD")
      status.branch = "detached";
  }

  status.ahead = extractCount(header, "ahead ");
  status.behind = extractCount(header, "behind ");
}

} // namespace

std::string GitRepoStatus::branchLabel() const {
  if (!isRepo || branch.empty())
    return "";
  std::string label = branch;
  if (ahead > 0)
    label += " ↑" + std::to_string(ahead);
  if (behind > 0)
    label += " ↓" + std::to_string(behind);
  return label;
}

std::string GitStatusParser::unquotePath(const std::string& path) {
  if (path.size() < 2 || path.front() != '"' || path.back() != '"')
    return path;

  std::string out;
  out.reserve(path.size() - 2);
  for (size_t i = 1; i + 1 < path.size(); ++i) {
    char c = path[i];
    if (c == '\\' && i + 2 < path.size() + 1 && i + 1 < path.size() - 1) {
      char next = path[++i];
      switch (next) {
      case 'n': out += '\n'; break;
      case 't': out += '\t'; break;
      case 'r': out += '\r'; break;
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      default:
        // Preserve unknown escapes (including octal byte sequences) verbatim
        // rather than corrupting the filename.
        out += '\\';
        out += next;
        break;
      }
    } else {
      out += c;
    }
  }
  return out;
}

GitRepoStatus GitStatusParser::parse(const std::string& output,
                                     const std::string& stripPrefix) {
  GitRepoStatus status;
  std::istringstream stream(output);
  std::string line;

  while (std::getline(stream, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;

    if (line.rfind("## ", 0) == 0) {
      parseBranchHeader(line.substr(3), status);
      continue;
    }

    GitFileState entry;
    std::string path;

    if (line.rfind("?? ", 0) == 0) {
      entry.untracked = true;
      path = line.substr(3);
    } else if (line.rfind("!! ", 0) == 0) {
      continue; // ignored files are intentionally not shown
    } else if (line.size() > 3 && line[2] == ' ') {
      char x = line[0]; // index (staged) status
      char y = line[1]; // worktree status
      entry.staged = (x != ' ' && x != '?' && x != '!');
      entry.modified = (y != ' ' && y != '?' && y != '!');
      entry.conflict = (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D'));
      path = line.substr(3);

      // Renames/copies are reported as "old -> new"; track the new location.
      if (x == 'R' || x == 'C' || y == 'R' || y == 'C') {
        size_t arrow = path.find(" -> ");
        if (arrow != std::string::npos)
          path = path.substr(arrow + 4);
      }
    } else {
      continue;
    }

    path = unquotePath(path);
    if (!stripPrefix.empty()) {
      if (path.rfind(stripPrefix, 0) != 0)
        continue; // outside the directory being displayed
      path = path.substr(stripPrefix.size());
    }
    while (!path.empty() && path.back() == '/')
      path.pop_back();
    if (path.empty())
      continue;

    // Aggregate by the entry visible in this directory, so directories light
    // up when anything inside them changed.
    size_t slash = path.find('/');
    std::string name = (slash == std::string::npos) ? path : path.substr(0, slash);

    GitFileState& target = status.entries[name];
    target.staged = target.staged || entry.staged;
    target.modified = target.modified || entry.modified;
    target.untracked = target.untracked || entry.untracked;
    target.conflict = target.conflict || entry.conflict;
  }

  return status;
}

std::string GitStatusParser::badgeFor(const GitFileState& state) {
  if (state.conflict)
    return "!";
  if (state.modified)
    return "M";
  if (state.staged)
    return "+";
  if (state.untracked)
    return "?";
  return "";
}

int GitStatusParser::badgeColorFor(const GitFileState& state) {
  if (state.conflict)
    return 8; // red
  if (state.modified)
    return 9; // yellow
  if (state.staged)
    return 7; // green
  if (state.untracked)
    return 15; // cyan
  return 2;
}
