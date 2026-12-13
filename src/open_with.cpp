#include "open_with.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string trim(const std::string& value) {
  const size_t first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return "";
  const size_t last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::string lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

std::vector<std::string> split(const std::string& value, char delimiter) {
  std::vector<std::string> parts;
  std::stringstream stream(value);
  std::string part;
  while (std::getline(stream, part, delimiter)) {
    part = trim(part);
    if (!part.empty())
      parts.push_back(part);
  }
  return parts;
}

std::string environmentValue(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

std::string homeDirectory() {
  std::string home = environmentValue("HOME");
  return home.empty() ? "/" : home;
}

std::vector<fs::path> pathList(const std::string& value, const std::string& fallback) {
  std::vector<fs::path> paths;
  for (const auto& part : split(value.empty() ? fallback : value, ':'))
    paths.emplace_back(part);
  return paths;
}

std::string readFile(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open())
    return "";
  std::ostringstream contents;
  contents << input.rdbuf();
  return contents.str();
}

std::map<std::string, std::string> desktopEntryValues(const std::string& contents) {
  std::map<std::string, std::string> values;
  std::istringstream stream(contents);
  std::string line;
  bool inDesktopEntry = false;
  while (std::getline(stream, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::string cleaned = trim(line);
    if (cleaned.empty() || cleaned.front() == '#')
      continue;
    if (cleaned.front() == '[' && cleaned.back() == ']') {
      inDesktopEntry = cleaned == "[Desktop Entry]";
      continue;
    }
    if (!inDesktopEntry)
      continue;
    const size_t equals = cleaned.find('=');
    if (equals == std::string::npos)
      continue;
    const std::string key = trim(cleaned.substr(0, equals));
    if (!key.empty() && values.count(key) == 0)
      values[key] = trim(cleaned.substr(equals + 1));
  }
  return values;
}

std::string localizedName(const std::map<std::string, std::string>& values,
                          const std::string& locale) {
  std::string normalized = locale;
  const size_t encoding = normalized.find('.');
  if (encoding != std::string::npos)
    normalized.resize(encoding);
  const size_t modifier = normalized.find('@');
  if (modifier != std::string::npos)
    normalized.resize(modifier);

  auto found = values.find("Name[" + normalized + "]");
  if (!normalized.empty() && found != values.end() && !found->second.empty())
    return found->second;
  const size_t underscore = normalized.find('_');
  if (underscore != std::string::npos) {
    found = values.find("Name[" + normalized.substr(0, underscore) + "]");
    if (found != values.end() && !found->second.empty())
      return found->second;
  }
  found = values.find("Name");
  return found == values.end() ? "" : found->second;
}

bool isExecutable(const std::string& program) {
  if (program.empty())
    return true;
  if (program.find('/') != std::string::npos)
    return access(program.c_str(), X_OK) == 0;

  for (const auto& directory : pathList(environmentValue("PATH"), "/usr/local/bin:/usr/bin:/bin")) {
    const fs::path candidate = directory / program;
    if (access(candidate.c_str(), X_OK) == 0)
      return true;
  }
  return false;
}

bool validMimeType(const std::string& mimeType) {
  const size_t slash = mimeType.find('/');
  if (slash == 0 || slash == std::string::npos || slash + 1 >= mimeType.size())
    return false;
  for (unsigned char c : mimeType) {
    if (std::isspace(c) || std::iscntrl(c) || c == ';' || c == '"' || c == '\'')
      return false;
  }
  return true;
}

std::string queryMimeType(const std::string& command) {
  FILE* pipe = popen(command.c_str(), "r");
  if (!pipe)
    return "";
  std::string output;
  char buffer[512];
  while (fgets(buffer, sizeof(buffer), pipe) != nullptr && output.size() < 4096)
    output += buffer;
  const int status = decodeSystemExitStatus(pclose(pipe));
  if (status != 0)
    return "";
  const size_t newline = output.find('\n');
  if (newline != std::string::npos)
    output.resize(newline);
  output = trim(output);
  return validMimeType(output) ? output : "";
}

struct MimeAssociations {
  std::vector<std::string> defaults;
  std::vector<std::string> added;
  std::set<std::string> removed;
};

void readMimeAssociations(const fs::path& path, const std::string& mimeType,
                          MimeAssociations& associations) {
  std::istringstream stream(readFile(path));
  std::string line;
  std::string section;
  while (std::getline(stream, line)) {
    const std::string cleaned = trim(line);
    if (cleaned.empty() || cleaned.front() == '#' || cleaned.front() == ';')
      continue;
    if (cleaned.front() == '[' && cleaned.back() == ']') {
      section = trim(cleaned.substr(1, cleaned.size() - 2));
      continue;
    }
    const size_t equals = cleaned.find('=');
    if (equals == std::string::npos || trim(cleaned.substr(0, equals)) != mimeType)
      continue;
    const auto ids = split(cleaned.substr(equals + 1), ';');
    if (section == "Default Applications") {
      associations.defaults.insert(associations.defaults.end(), ids.begin(), ids.end());
    } else if (section == "Added Associations") {
      associations.added.insert(associations.added.end(), ids.begin(), ids.end());
    } else if (section == "Removed Associations") {
      associations.removed.insert(ids.begin(), ids.end());
    }
  }
}

bool declaresMimeType(const std::string& declarations, const std::string& mimeType) {
  const std::string prefix = mimeType.substr(0, mimeType.find('/')) + "/*";
  for (const auto& declared : split(declarations, ';')) {
    if (declared == mimeType || declared == prefix)
      return true;
  }
  return false;
}

// Desktop Exec values are argument lists, not shell snippets. Parse quoting
// here and quote each resulting argument later when constructing /bin/sh input.
bool tokenizeExec(const std::string& exec, std::vector<std::string>& tokens) {
  size_t i = 0;
  while (i < exec.size()) {
    while (i < exec.size() && std::isspace(static_cast<unsigned char>(exec[i])))
      ++i;
    if (i >= exec.size())
      break;

    std::string token;
    bool quoted = false;
    while (i < exec.size()) {
      const char c = exec[i];
      if (!quoted && std::isspace(static_cast<unsigned char>(c)))
        break;
      if (c == '"') {
        quoted = !quoted;
        ++i;
        continue;
      }
      if (c == '\\' && i + 1 < exec.size()) {
        token += exec[i + 1];
        i += 2;
        continue;
      }
      token += c;
      ++i;
    }
    if (quoted)
      return false;
    tokens.push_back(token);
  }
  return true;
}

fs::path absolutePath(const fs::path& path) {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec);
  return ec ? path : absolute;
}

std::string fileUri(const fs::path& path) {
  const std::string input = absolutePath(path).string();
  static const char hex[] = "0123456789ABCDEF";
  std::string result = "file://";
  for (unsigned char c : input) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
      result += static_cast<char>(c);
    } else {
      result += '%';
      result += hex[c >> 4];
      result += hex[c & 0x0F];
    }
  }
  return result;
}

void appendArgument(std::vector<std::string>& arguments, const std::string& argument) {
  if (!argument.empty())
    arguments.push_back(argument);
}

std::string shellCommand(const OpenWithApplication& application,
                         const std::vector<fs::path>& paths) {
  std::vector<std::string> execTokens;
  if (!tokenizeExec(application.exec, execTokens))
    return "";

  std::vector<std::string> arguments;
  bool hasFileField = false;
  for (const auto& token : execTokens) {
    if (token == "%f" || token == "%F" || token == "%u" || token == "%U") {
      hasFileField = true;
      const bool uri = token == "%u" || token == "%U";
      const bool multiple = token == "%F" || token == "%U";
      const size_t count = multiple ? paths.size() : std::min<size_t>(1, paths.size());
      for (size_t i = 0; i < count; ++i)
        appendArgument(arguments, uri ? fileUri(paths[i]) : absolutePath(paths[i]).string());
    } else if (token == "%i") {
      if (!application.icon.empty()) {
        arguments.push_back("--icon");
        arguments.push_back(application.icon);
      }
    } else if (token == "%c") {
      appendArgument(arguments, application.name);
    } else if (token == "%k") {
      appendArgument(arguments, application.desktopFile);
    } else if (token == "%%") {
      arguments.push_back("%");
    } else if (token.size() == 2 && token.front() == '%') {
      // Deprecated and unknown field codes are removed as required by the
      // desktop-entry specification.
      continue;
    } else {
      std::string expanded = token;
      size_t percent = 0;
      while ((percent = expanded.find("%%", percent)) != std::string::npos)
        expanded.replace(percent, 2, "%");
      appendArgument(arguments, expanded);
    }
  }
  if (!hasFileField) {
    for (const auto& path : paths)
      appendArgument(arguments, absolutePath(path).string());
  }
  if (arguments.empty())
    return "";

  std::string command;
  for (const auto& argument : arguments) {
    if (!command.empty())
      command += ' ';
    command += escapeShellArg(argument);
  }
  if (!application.workingDirectory.empty())
    command = "( cd " + escapeShellArg(application.workingDirectory) + " && " + command + " )";
  return command;
}

bool hasSingleFileField(const std::string& exec) {
  std::vector<std::string> tokens;
  if (!tokenizeExec(exec, tokens))
    return false;
  bool single = false;
  for (const auto& token : tokens) {
    if (token == "%F" || token == "%U")
      return false;
    if (token == "%f" || token == "%u")
      single = true;
  }
  return single;
}

} // namespace

OpenWithEnvironment openWithEnvironmentFromProcess() {
  OpenWithEnvironment environment;
  const fs::path configHome = environmentValue("XDG_CONFIG_HOME").empty()
                                  ? fs::path(homeDirectory()) / ".config"
                                  : fs::path(environmentValue("XDG_CONFIG_HOME"));
  const fs::path dataHome = environmentValue("XDG_DATA_HOME").empty()
                                ? fs::path(homeDirectory()) / ".local/share"
                                : fs::path(environmentValue("XDG_DATA_HOME"));
  const auto configDirs = pathList(environmentValue("XDG_CONFIG_DIRS"), "/etc/xdg");
  const auto dataDirs = pathList(environmentValue("XDG_DATA_DIRS"), "/usr/local/share:/usr/share");

  environment.applicationDirs.push_back(dataHome / "applications");
  for (const auto& directory : dataDirs)
    environment.applicationDirs.push_back(directory / "applications");

  const auto desktops = split(environmentValue("XDG_CURRENT_DESKTOP"), ':');
  const std::string desktop = lower(desktops.empty() ? "" : desktops.front());
  auto addMimeAppsLocations = [&](const fs::path& base) {
    if (!desktop.empty())
      environment.mimeAppsFiles.push_back(base / (desktop + "-mimeapps.list"));
    environment.mimeAppsFiles.push_back(base / "mimeapps.list");
  };
  addMimeAppsLocations(configHome);
  for (const auto& directory : configDirs)
    addMimeAppsLocations(directory);
  addMimeAppsLocations(dataHome / "applications");
  for (const auto& directory : dataDirs)
    addMimeAppsLocations(directory / "applications");

  environment.locale = environmentValue("LC_ALL");
  if (environment.locale.empty())
    environment.locale = environmentValue("LC_MESSAGES");
  if (environment.locale.empty())
    environment.locale = environmentValue("LANG");
  return environment;
}

std::optional<OpenWithApplication> parseDesktopApplication(const std::string& contents,
                                                           const std::string& id,
                                                           const std::string& locale,
                                                           const std::string& desktopFile) {
  const auto values = desktopEntryValues(contents);
  auto get = [&](const std::string& key) -> std::string {
    const auto found = values.find(key);
    return found == values.end() ? "" : found->second;
  };
  if (get("Type") != "Application" || lower(get("Hidden")) == "true" || get("Exec").empty())
    return std::nullopt;

  OpenWithApplication application;
  application.id = id;
  application.name = localizedName(values, locale);
  if (application.name.empty())
    application.name = id;
  application.genericName = get("GenericName");
  application.exec = get("Exec");
  application.icon = get("Icon");
  application.tryExec = get("TryExec");
  application.desktopFile = desktopFile;
  application.workingDirectory = get("Path");
  application.terminal = lower(get("Terminal")) == "true";
  application.noDisplay = lower(get("NoDisplay")) == "true";
  return application;
}

std::string detectOpenWithMimeType(const fs::path& path) {
  const std::string quoted = escapeShellArg(path.string());
  std::string mimeType = queryMimeType("xdg-mime query filetype " + quoted + " 2>/dev/null </dev/null");
  if (!mimeType.empty())
    return mimeType;
  return queryMimeType("file --brief --mime-type -- " + quoted + " 2>/dev/null </dev/null");
}

std::vector<OpenWithApplication> discoverOpenWithApplications(
    const std::string& mimeType, const OpenWithEnvironment& environment) {
  std::vector<OpenWithApplication> result;
  if (!validMimeType(mimeType))
    return result;

  std::map<std::string, OpenWithApplication> applications;
  std::map<std::string, std::string> mimeDeclarations;
  std::error_code ec;
  for (const auto& directory : environment.applicationDirs) {
    ec.clear();
    fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
      if (ec) {
        ec.clear();
        continue;
      }
      if (!it->is_regular_file(ec) || it->path().extension() != ".desktop")
        continue;
      const std::string id = it->path().filename().string();
      if (applications.count(id) != 0)
        continue;
      const std::string contents = readFile(it->path());
      auto application = parseDesktopApplication(contents, id, environment.locale,
                                                 it->path().string());
      if (!application)
        continue;
      const auto values = desktopEntryValues(contents);
      const auto declarations = values.find("MimeType");
      if (declarations != values.end())
        mimeDeclarations[id] = declarations->second;
      applications[id] = *application;
    }
  }

  MimeAssociations associations;
  for (const auto& path : environment.mimeAppsFiles)
    readMimeAssociations(path, mimeType, associations);

  std::set<std::string> included;
  auto appendApplication = [&](const std::string& id, bool explicitAssociation) {
    if (included.count(id) != 0 || associations.removed.count(id) != 0)
      return;
    const auto found = applications.find(id);
    if (found == applications.end() || !isExecutable(found->second.tryExec))
      return;
    if (found->second.noDisplay && !explicitAssociation)
      return;
    included.insert(id);
    result.push_back(found->second);
  };

  for (const auto& id : associations.defaults) {
    const size_t previousSize = result.size();
    appendApplication(id, true);
    if (result.size() > previousSize) {
      result.back().isDefault = true;
      break;
    }
  }
  for (const auto& id : associations.added)
    appendApplication(id, true);

  std::vector<std::string> declared;
  for (const auto& entry : mimeDeclarations) {
    if (declaresMimeType(entry.second, mimeType))
      declared.push_back(entry.first);
  }
  std::sort(declared.begin(), declared.end(), [&](const std::string& left, const std::string& right) {
    const std::string leftName = lower(applications[left].name);
    const std::string rightName = lower(applications[right].name);
    return leftName == rightName ? left < right : leftName < rightName;
  });
  for (const auto& id : declared)
    appendApplication(id, false);
  return result;
}

std::vector<std::string> buildOpenWithCommands(const OpenWithApplication& application,
                                               const std::vector<fs::path>& paths) {
  std::vector<std::string> commands;
  if (paths.empty())
    return commands;
  if (hasSingleFileField(application.exec)) {
    for (const auto& path : paths) {
      std::string command = shellCommand(application, {path});
      if (!command.empty())
        commands.push_back(command);
    }
  } else {
    std::string command = shellCommand(application, paths);
    if (!command.empty())
      commands.push_back(command);
  }
  return commands;
}

bool setOpenWithDefault(const std::string& mimeType, const std::string& desktopId,
                        std::string* errorMessage) {
  if (!validMimeType(mimeType) || desktopId.empty() ||
      desktopId.find_first_of("/\\ \t\r\n") != std::string::npos) {
    if (errorMessage)
      *errorMessage = "Invalid MIME type or desktop application ID";
    return false;
  }
  const std::string command = "xdg-mime default " + escapeShellArg(desktopId) + " " +
                              escapeShellArg(mimeType) + " 2>&1 </dev/null";
  FILE* pipe = popen(command.c_str(), "r");
  if (!pipe) {
    if (errorMessage)
      *errorMessage = "Could not start xdg-mime";
    return false;
  }
  std::string output;
  char buffer[512];
  while (fgets(buffer, sizeof(buffer), pipe) != nullptr && output.size() < 4096)
    output += buffer;
  const int status = decodeSystemExitStatus(pclose(pipe));
  if (status == 0)
    return true;
  if (errorMessage) {
    *errorMessage = trim(output);
    if (errorMessage->empty())
      *errorMessage = "xdg-mime exited with code " + std::to_string(status);
  }
  return false;
}
