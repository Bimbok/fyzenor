#ifndef OPEN_WITH_H
#define OPEN_WITH_H

#include "utils.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// XDG application discovery is kept independent from ncurses so association
// parsing and command construction can be tested without a terminal.
struct OpenWithEnvironment {
  // Both lists are ordered from highest to lowest priority.
  std::vector<fs::path> applicationDirs;
  std::vector<fs::path> mimeAppsFiles;
  std::string locale;
};

struct OpenWithApplication {
  std::string id; // Desktop-file ID, e.g. org.gnome.gedit.desktop
  std::string name;
  std::string genericName;
  std::string exec;
  std::string icon;
  std::string tryExec;
  std::string desktopFile;
  std::string workingDirectory;
  bool terminal = false;
  bool noDisplay = false;
  bool isDefault = false;
};

OpenWithEnvironment openWithEnvironmentFromProcess();

// Parses one [Desktop Entry]. Invalid, non-application, and Hidden entries
// return nullopt. NoDisplay entries are retained for explicit associations.
std::optional<OpenWithApplication> parseDesktopApplication(const std::string& contents,
                                                           const std::string& id,
                                                           const std::string& locale = "",
                                                           const std::string& desktopFile = "");

// Detects the content MIME type with xdg-mime, falling back to file(1).
std::string detectOpenWithMimeType(const fs::path& path);

// Returns compatible applications with the current default first. Explicit
// Added Associations follow, then applications declaring the MIME type.
std::vector<OpenWithApplication> discoverOpenWithApplications(
    const std::string& mimeType, const OpenWithEnvironment& environment);

// Builds one or more shell commands. Applications accepting only %f/%u are
// launched once per file; %F/%U and commands without file fields accept the
// whole selection. All expanded arguments are shell-quoted.
std::vector<std::string> buildOpenWithCommands(const OpenWithApplication& application,
                                               const std::vector<fs::path>& paths);

// Persists a default through xdg-mime. The desktop ID must come from the
// discovered application list; paths are never accepted by this operation.
bool setOpenWithDefault(const std::string& mimeType, const std::string& desktopId,
                        std::string* errorMessage = nullptr);

#endif // OPEN_WITH_H
