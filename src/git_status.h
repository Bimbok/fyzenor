#ifndef GIT_STATUS_H
#define GIT_STATUS_H

#include <string>
#include <unordered_map>

// Aggregated VCS state for one directory entry. Directories inherit the union
// of the states reported for anything beneath them.
struct GitFileState {
  bool staged = false;
  bool modified = false;
  bool untracked = false;
  bool conflict = false;
};

struct GitRepoStatus {
  bool isRepo = false;
  std::string branch;
  int ahead = 0;
  int behind = 0;
  // Keyed by entry name within the directory that was queried.
  std::unordered_map<std::string, GitFileState> entries;

  // e.g. "main ↑2 ↓1" (arrows omitted when there is nothing to report).
  std::string branchLabel() const;
};

// Parses `git status --porcelain=v1 --branch` output. Porcelain paths are
// always repository-root relative, so callers pass stripPrefix (the queried
// directory's path inside the repo, with a trailing slash) to reduce them to
// directory-local entries. Kept free of process/UI dependencies for testing.
class GitStatusParser {
public:
  static GitRepoStatus parse(const std::string& output, const std::string& stripPrefix = "");

  // One-character badge plus the ncurses color pair to render it with.
  // conflict "!" (red) > modified "M" (yellow) > staged "+" (green) >
  // untracked "?" (cyan). Empty badge means clean / no entry.
  static std::string badgeFor(const GitFileState& state);
  static int badgeColorFor(const GitFileState& state);

  static std::string unquotePath(const std::string& path);
};

#endif // GIT_STATUS_H
