#include "archive_browser.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace {

std::string lowerExt(const fs::path& p) {
  std::string ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return ext;
}

std::string trimTrailingSlash(std::string s) {
  while (!s.empty() && s.back() == '/')
    s.pop_back();
  return s;
}

} // namespace

bool ArchiveBrowser::isZipFamily(const fs::path& archive) {
  static const std::set<std::string> zipExts = {".zip", ".jar", ".war", ".apk", ".apks",
                                                ".apkm", ".xapk", ".aab"};
  return zipExts.count(lowerExt(archive)) > 0;
}

std::string ArchiveBrowser::listCommand(const fs::path& archive) {
  const std::string escaped = escapeShellArg(archive.string());
  if (isCommandAvailable("bsdtar"))
    return "bsdtar -tf " + escaped + " 2>/dev/null";
  if (isZipFamily(archive) && isCommandAvailable("unzip"))
    return "unzip -Z1 " + escaped + " 2>/dev/null";
  if (isCommandAvailable("7z"))
    return "7z l -ba " + escaped + " 2>/dev/null";
  if (isCommandAvailable("tar"))
    return "tar -tf " + escaped + " 2>/dev/null";
  if (isCommandAvailable("unzip"))
    return "unzip -Z1 " + escaped + " 2>/dev/null";
  return "";
}

std::string ArchiveBrowser::previewCommand(const fs::path& archive, const std::string& member) {
  const std::string a = escapeShellArg(archive.string());
  const std::string m = escapeShellArg(member);
  if (isCommandAvailable("bsdtar"))
    return "bsdtar -xOf " + a + " " + m + " 2>/dev/null";
  if (isZipFamily(archive) && isCommandAvailable("unzip"))
    return "unzip -p " + a + " " + m + " 2>/dev/null";
  if (isCommandAvailable("7z"))
    return "7z x -so " + a + " " + m + " 2>/dev/null";
  if (isCommandAvailable("tar"))
    return "tar -xOf " + a + " " + m + " 2>/dev/null";
  if (isCommandAvailable("unzip"))
    return "unzip -p " + a + " " + m + " 2>/dev/null";
  return "";
}

std::string ArchiveBrowser::extractCommand(const fs::path& archive, const fs::path& destDir,
                                           const std::vector<std::string>& members) {
  const std::string a = escapeShellArg(archive.string());
  const std::string d = escapeShellArg(destDir.string());
  std::string args;
  for (const auto& member : members) {
    if (!isSafeMemberPath(member))
      continue;
    args += " " + escapeShellArg(member);
  }
  // Members were requested explicitly but every one was unsafe: do nothing.
  if (!members.empty() && args.empty())
    return "";

  if (isCommandAvailable("bsdtar"))
    return "bsdtar -xf " + a + " -C " + d + args + " 2>/dev/null";
  if (isZipFamily(archive) && isCommandAvailable("unzip"))
    return "unzip -q -o " + a + args + " -d " + d + " 2>/dev/null";
  if (isCommandAvailable("7z"))
    return "7z x -y " + a + " -o" + d + args + " 2>/dev/null";
  if (isCommandAvailable("tar"))
    return "tar -xf " + a + " -C " + d + args + " 2>/dev/null";
  if (isCommandAvailable("unzip"))
    return "unzip -q -o " + a + args + " -d " + d + " 2>/dev/null";
  return "";
}

std::vector<ArchiveMember> ArchiveBrowser::parseListing(const std::string& output) {
  std::vector<ArchiveMember> members;
  std::istringstream stream(output);
  std::string line;

  while (std::getline(stream, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;

    // `7z l -ba` rows: "YYYY-MM-DD HH:MM:SS ATTRS SIZE PACKED PATH..."
    bool looksLike7z = line.size() > 20 && std::isdigit((unsigned char)line[0]) &&
                       std::isdigit((unsigned char)line[1]) && line[4] == '-' && line[7] == '-' &&
                       line[10] == ' ';
    if (looksLike7z) {
      // Fixed columns: "YYYY-MM-DD HH:MM:SS" then attrs, size, packed, path.
      size_t p = 19;
      auto nextToken = [&](std::string& tok) {
        while (p < line.size() && line[p] == ' ')
          ++p;
        size_t start = p;
        while (p < line.size() && line[p] != ' ')
          ++p;
        tok = line.substr(start, p - start);
        return !tok.empty();
      };

      std::string attrs, sizeStr, packed;
      if (!nextToken(attrs) || !nextToken(sizeStr) || !nextToken(packed))
        continue;
      while (p < line.size() && line[p] == ' ')
        ++p;
      std::string path = line.substr(p);

      ArchiveMember member;
      member.path = path;
      member.isDir = !attrs.empty() && (attrs[0] == 'D' || attrs[0] == 'd');
      try {
        member.size = std::stoull(sizeStr);
      } catch (...) {
        member.size = 0;
      }
      if (!member.path.empty())
        members.push_back(member);
      continue;
    }

    // Plain path-per-line listings (bsdtar, tar, unzip -Z1).
    ArchiveMember member;
    member.path = line;
    member.isDir = !line.empty() && line.back() == '/';
    member.size = 0;
    members.push_back(member);
  }
  return members;
}

std::vector<ArchiveMember> ArchiveBrowser::childrenOf(const std::vector<ArchiveMember>& all,
                                                      const std::string& prefix) {
  std::map<std::string, ArchiveMember> unique;
  const std::string base = prefix.empty() ? "" : prefix + "/";

  for (const auto& member : all) {
    std::string path = trimTrailingSlash(member.path);
    if (path.empty() || path.size() < base.size() || path.rfind(base, 0) != 0)
      continue;

    std::string rest = path.substr(base.size());
    if (rest.empty())
      continue;
    size_t slash = rest.find('/');
    bool isDir = member.isDir || slash != std::string::npos;
    std::string name = (slash == std::string::npos) ? rest : rest.substr(0, slash);

    auto it = unique.find(name);
    if (it == unique.end()) {
      ArchiveMember child;
      child.path = base + name;
      child.isDir = isDir;
      child.size = member.size;
      unique.emplace(name, child);
    } else {
      it->second.isDir = it->second.isDir || isDir;
      if (slash == std::string::npos)
        it->second.size = member.size; // exact file entry beats a parent dir
    }
  }

  std::vector<ArchiveMember> result;
  result.reserve(unique.size());
  for (auto& kv : unique)
    result.push_back(kv.second);
  return result;
}

std::string ArchiveBrowser::joinPrefix(const std::string& prefix, const std::string& name) {
  return prefix.empty() ? name : prefix + "/" + name;
}

std::string ArchiveBrowser::parentPrefix(const std::string& prefix) {
  if (prefix.empty())
    return "";
  size_t slash = prefix.find_last_of('/');
  return (slash == std::string::npos) ? "" : prefix.substr(0, slash);
}

bool ArchiveBrowser::isSafeMemberPath(const std::string& member) {
  if (member.empty() || member.find('\0') != std::string::npos)
    return false;

  // Treat backslashes as separators too, so traversal cannot hide behind
  // Windows-style paths even when extracting on POSIX.
  std::string normalized = member;
  std::replace(normalized.begin(), normalized.end(), '\\', '/');

  if (normalized.front() == '/')
    return false;
  // Windows drive / UNC paths must never be written as-is.
  if (normalized.size() >= 2 && std::isalpha((unsigned char)normalized[0]) && normalized[1] == ':')
    return false;

  std::istringstream parts(normalized);
  std::string part;
  while (std::getline(parts, part, '/')) {
    if (part == "..")
      return false;
  }
  return true;
}
