#ifndef ARCHIVE_BROWSER_H
#define ARCHIVE_BROWSER_H

#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// One entry inside an archive. Paths always use '/' and never start with it.
struct ArchiveMember {
  std::string path;
  uintmax_t size = 0;
  bool isDir = false;
};

// Read-only archive navigation helpers. Parsing and path handling are kept free
// of process/UI dependencies so they can be unit tested directly.
class ArchiveBrowser {
public:
  // Listing / preview / extraction commands for the first available tool
  // (bsdtar preferred, then unzip/7z/tar). Empty string means unsupported.
  static std::string listCommand(const fs::path& archive);
  static std::string previewCommand(const fs::path& archive, const std::string& member);
  static std::string extractCommand(const fs::path& archive, const fs::path& destDir,
                                    const std::vector<std::string>& members);

  // Parses path-per-line output (bsdtar/tar/unzip -Z1) and `7z l -ba` output.
  static std::vector<ArchiveMember> parseListing(const std::string& output);

  // Immediate children of prefix ("" = archive root), with directories
  // synthesized from nested member paths and de-duplicated.
  static std::vector<ArchiveMember> childrenOf(const std::vector<ArchiveMember>& all,
                                               const std::string& prefix);

  static std::string joinPrefix(const std::string& prefix, const std::string& name);
  static std::string parentPrefix(const std::string& prefix);

  // Zip-slip / traversal guard used before extracting anything.
  static bool isSafeMemberPath(const std::string& member);

private:
  static bool isZipFamily(const fs::path& archive);
};

#endif // ARCHIVE_BROWSER_H
