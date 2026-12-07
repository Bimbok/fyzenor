#include "file_manager.h"
#include "utils.h"
#include <iostream>

namespace {
bool parseFlagValue(int& i, int argc, char* argv[], const std::string& flag, std::string& out,
                    bool& matched) {
  std::string arg = argv[i];
  if (arg == flag) {
    matched = true;
    if (i + 1 < argc) {
      out = argv[++i];
      return true;
    }
    return false;
  }
  if (arg.rfind(flag + "=", 0) == 0) {
    matched = true;
    out = arg.substr(flag.length() + 1);
    return true;
  }
  matched = false;
  return false;
}
} // namespace

int main(int argc, char* argv[]) {
  globalStartTime = std::chrono::steady_clock::now();
  std::string startPath = "";
  std::string chooserFile = "";
  std::string cwdFile = "";

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    bool matched = false;
    std::string val;

    if (arg == "-v" || arg == "--version") {
      std::cout << "Fyzenor version " << FYZENOR_VERSION << std::endl;
      return 0;
    } else if (arg == "-h" || arg == "--help") {
      std::cout << "Fyzenor - The Blazing Fast, Modern C++ Terminal File Manager" << std::endl;
      std::cout << "Usage: fyzenor [options] [path]" << std::endl;
      std::cout << "\nArguments:" << std::endl;
      std::cout << "  [path]                Directory to open, or file to select" << std::endl;
      std::cout << "\nOptions:" << std::endl;
      std::cout << "  --chooser-file <file> Write chosen files to this file on exit" << std::endl;
      std::cout << "  --cwd-file <file>     Write the last working directory to this file on exit"
                << std::endl;
      std::cout << "  --shell-init <shell>  Print shell wrapper (bash, zsh, fish, nu)" << std::endl;
      std::cout << "  -v, --version         Show version information" << std::endl;
      std::cout << "  -h, --help            Show this help message" << std::endl;
      return 0;
    } else if (parseFlagValue(i, argc, argv, "--shell-init", val, matched) || matched) {
      std::string script = getShellInitScript(val);
      if (script.empty()) {
        std::cerr << "Unsupported or missing shell: '" << val
                  << "'. Supported: bash, zsh, fish, nu" << std::endl;
        return 1;
      }
      std::cout << script;
      return 0;
    } else if (parseFlagValue(i, argc, argv, "--chooser-file", chooserFile, matched) || matched) {
      if (chooserFile.empty()) {
        std::cerr << "Missing value for --chooser-file" << std::endl;
        return 1;
      }
    } else if (parseFlagValue(i, argc, argv, "--cwd-file", cwdFile, matched) || matched) {
      if (cwdFile.empty()) {
        std::cerr << "Missing value for --cwd-file" << std::endl;
        return 1;
      }
    } else if (!arg.empty() && arg[0] != '-') {
      if (startPath.empty()) {
        startPath = arg;
      }
    }
  }

  installSignalHandlers();
  loadConfiguration();
  try {
    FileManager fm(startPath, chooserFile, cwdFile);
    fm.run();
  } catch (const std::exception& e) {
    std::cerr << "Fyzenor fatal error: " << e.what() << std::endl;
    return 1;
  } catch (...) {
    std::cerr << "Fyzenor encountered an unexpected fatal error." << std::endl;
    return 1;
  }
  return 0;
}
