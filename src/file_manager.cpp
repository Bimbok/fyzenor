#include "file_manager.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <grp.h>
#include <iostream>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sstream>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

FileManager::GridLayout FileManager::computeGridLayout(int winW, int winH) {
  GridLayout gl;
  gl.usableW = std::max(0, winW - 2);
  gl.usableH = std::max(0, winH - 2);
  gl.cardW = (gl.usableW < 20) ? std::max(10, gl.usableW) : 20;
  gl.gapX = 1;
  gl.cardH = 7;
  gl.gapY = (gl.usableH >= 32) ? 1 : 0;

  gl.numCols = std::max(1, (gl.usableW + gl.gapX) / (gl.cardW + gl.gapX));
  gl.totalGridW = gl.numCols * gl.cardW + (gl.numCols - 1) * gl.gapX;
  gl.startX = 1 + (gl.usableW - gl.totalGridW) / 2;
  if (gl.startX < 1) gl.startX = 1;

  int minInspH = (gl.usableH >= 16) ? 3 : (gl.usableH >= 12 ? 2 : 0);
  int availGridH = gl.usableH - minInspH;
  gl.visibleRows = std::max(1, (availGridH + gl.gapY) / (gl.cardH + gl.gapY));
  gl.totalGridH = gl.visibleRows * gl.cardH + (gl.visibleRows - 1) * gl.gapY;
  gl.remainingH = gl.usableH - gl.totalGridH;
  gl.showInspector = (gl.remainingH >= 2);
  gl.inspH = gl.showInspector ? std::min(3, gl.remainingH) : 0;
  int extraSpace = gl.remainingH - gl.inspH;
  gl.startY = 1 + (extraSpace > 0 ? extraSpace / 2 : 0);
  return gl;
}

int FileManager::getGridNumCols() const {
  int w = winCurrent ? getmaxx(winCurrent) : width;
  int h = winCurrent ? getmaxy(winCurrent) : height;
  return computeGridLayout(w, h).numCols;
}

void FileManager::saveCurrentDirCursor() {
  if (currentFiles.empty())
    return;
  DirCursorState state;
  state.selectedIndex = selectedIndex;
  state.scrollOffset = scrollOffset;
  state.gridScrollRow = gridScrollRow;
  if (selectedIndex < currentFiles.size()) {
    state.selectedPath = currentFiles[selectedIndex].path;
  }
  std::string key = currentPath.string();
  if (dirCursorHistory.size() >= 1000 && dirCursorHistory.find(key) == dirCursorHistory.end()) {
    dirCursorHistory.erase(dirCursorHistory.begin());
  }
  dirCursorHistory[key] = state;
}

void FileManager::restoreDirCursor(const fs::path& preferredTarget) {
  if (currentFiles.empty()) {
    selectedIndex = 0;
    scrollOffset = 0;
    return;
  }

  // 1. If preferredTarget specified (e.g. came from child directory)
  if (!preferredTarget.empty()) {
    for (size_t i = 0; i < currentFiles.size(); ++i) {
      if (currentFiles[i].path == preferredTarget ||
          currentFiles[i].name == preferredTarget.filename().string()) {
        selectedIndex = i;
        int visibleH = height - 4;
        if (visibleH > 0 && selectedIndex >= (size_t)visibleH) {
          scrollOffset = (selectedIndex > 5) ? selectedIndex - 5 : 0;
        } else {
          scrollOffset = 0;
        }
        return;
      }
    }
  }

  // 2. Otherwise check history for currentPath
  auto it = dirCursorHistory.find(currentPath.string());
  if (it != dirCursorHistory.end()) {
    const auto& state = it->second;
    bool found = false;
    if (!state.selectedPath.empty()) {
      for (size_t i = 0; i < currentFiles.size(); ++i) {
        if (currentFiles[i].path == state.selectedPath) {
          selectedIndex = i;
          found = true;
          break;
        }
      }
    }
    if (!found) {
      if (state.selectedIndex < currentFiles.size()) {
        selectedIndex = state.selectedIndex;
      } else {
        selectedIndex = currentFiles.size() - 1;
      }
    }

    int visibleH = height - 4;
    if (visibleH > 0) {
      if (selectedIndex < state.scrollOffset || selectedIndex >= state.scrollOffset + visibleH) {
        scrollOffset = (selectedIndex > 5) ? selectedIndex - 5 : 0;
      } else {
        scrollOffset = state.scrollOffset;
      }
    } else {
      scrollOffset = 0;
    }
    gridScrollRow = state.gridScrollRow;
    return;
  }

  // 3. Default fallback
  selectedIndex = 0;
  scrollOffset = 0;
}

uint64_t FileManager::getDirectorySize(const fs::path& dir) {
  uint64_t size = 0;
  std::error_code ec;
  auto it =
      fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
  auto end = fs::recursive_directory_iterator();
  while (it != end) {
    std::error_code entryEc;
    if (it->is_symlink(entryEc)) {
      it.increment(ec);
      if (ec)
        ec.clear();
      continue;
    }
    if (fs::is_regular_file(it->status(entryEc))) {
      uintmax_t fsize = fs::file_size(it->path(), entryEc);
      if (!entryEc && fsize != static_cast<uintmax_t>(-1)) {
        size += fsize;
      }
    }
    it.increment(ec);
    if (ec)
      ec.clear();
  }
  return size;
}

void FileManager::changeDirectory(const fs::path& target, bool recordHistory,
                     const fs::path& preferredSelect) {
  if (isArchiveMode)
    exitArchive();
  std::error_code dirEc;
  if (!fs::is_directory(target, dirEc)) {
    setStatus("Not a directory: " + target.string());
    return;
  }
  if (currentPath == target)
    return;
  clearDirectRender();
  saveCurrentDirCursor();
  if (recordHistory) {
    if (activeTabIndex < tabs.size()) {
      auto& tab = tabs[activeTabIndex];
      if (tab.backHistory.empty() || tab.backHistory.back() != currentPath) {
        tab.backHistory.push_back(currentPath);
        if (tab.backHistory.size() > 100) {
          tab.backHistory.erase(tab.backHistory.begin());
        }
      }
      tab.forwardHistory.clear();
    }
  }
  currentPath = target;
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].currentPath = currentPath;
  }
  multiSelection.clear();
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection.clear();
  }
  {
    std::lock_guard<std::mutex> tLock(gridThumbnailMutex);
    gridThumbnailQueue.clear();
    gridThumbnailPending.clear();
  }
  syncProcessWorkingDir(currentPath);
  reloadAll();
  restoreDirCursor(preferredSelect);
}

void FileManager::handleGoBack() {
  if (activeTabIndex >= tabs.size())
    return;
  auto& tab = tabs[activeTabIndex];
  if (tab.backHistory.empty()) {
    setStatus("No back history");
    return;
  }
  clearDirectRender();
  saveCurrentDirCursor();
  tab.forwardHistory.push_back(currentPath);
  if (tab.forwardHistory.size() > 100) {
    tab.forwardHistory.erase(tab.forwardHistory.begin());
  }

  fs::path target = tab.backHistory.back();
  tab.backHistory.pop_back();

  currentPath = target;
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].currentPath = currentPath;
  }
  multiSelection.clear();
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection.clear();
  }
  syncProcessWorkingDir(currentPath);
  reloadAll();
  restoreDirCursor();
  setStatus("Navigated back");
}

void FileManager::handleGoForward() {
  if (activeTabIndex >= tabs.size())
    return;
  auto& tab = tabs[activeTabIndex];
  if (tab.forwardHistory.empty()) {
    setStatus("No forward history");
    return;
  }
  clearDirectRender();
  saveCurrentDirCursor();
  tab.backHistory.push_back(currentPath);
  if (tab.backHistory.size() > 100) {
    tab.backHistory.erase(tab.backHistory.begin());
  }

  fs::path target = tab.forwardHistory.back();
  tab.forwardHistory.pop_back();

  currentPath = target;
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].currentPath = currentPath;
  }
  multiSelection.clear();
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection.clear();
  }
  syncProcessWorkingDir(currentPath);
  reloadAll();
  restoreDirCursor();
  setStatus("Navigated forward");
}

bool FileManager::enterArchive(const fs::path& archive) {
  std::string cmd = ArchiveBrowser::listCommand(archive);
  if (cmd.empty()) {
    setStatus("No archive tool found (need bsdtar, unzip, 7z or tar)");
    return false;
  }

  std::string output;
  FILE* pipe = popen(("( " + cmd + " ) < /dev/null").c_str(), "r");
  if (pipe) {
    char buf[4096];
    const size_t MAX_LISTING_BYTES = 8 * 1024 * 1024;
    while (fgets(buf, sizeof(buf), pipe)) {
      output += buf;
      if (output.size() > MAX_LISTING_BYTES)
        break;
    }
    pclose(pipe);
  }

  auto members = ArchiveBrowser::parseListing(output);
  if (members.empty()) {
    setStatus("Archive is empty or could not be read");
    return false;
  }

  clearDirectRender();
  saveCurrentDirCursor();
  archiveRealDir = currentPath;
  archiveFile = archive;
  archiveAllMembers = std::move(members);
  archivePrefix = "";
  isArchiveMode = true;
  multiSelection.clear();
  selectedIndex = 0;
  scrollOffset = 0;
  reloadArchiveListing();
  setStatus("Archive: " + archive.filename().string() + " (" +
            std::to_string(archiveAllMembers.size()) + " entries, read-only)");
  return true;
}

void FileManager::exitArchive() {
  if (!isArchiveMode)
    return;
  isArchiveMode = false;
  archiveAllMembers.clear();
  archivePrefix = "";
  archiveFile.clear();
  multiSelection.clear();
  clearDirectRender();
  loadDirectory(currentPath, currentFiles);
  loadParent();
  if (activeTabIndex < tabs.size())
    tabs[activeTabIndex].currentFiles = currentFiles;
  restoreDirCursor();
}

void FileManager::reloadArchiveListing() {
  if (!isArchiveMode)
    return;

  auto children = ArchiveBrowser::childrenOf(archiveAllMembers, archivePrefix);
  currentFiles.clear();
  currentFiles.reserve(children.size());
  for (const auto& member : children) {
    FileEntry fe(fs::path(member.path));
    fe.is_directory = member.isDir;
    fe.size = member.size;
    fe.is_empty_directory = false;
    fe.modified_time_str = "-";
    currentFiles.push_back(std::move(fe));
  }
  sortList(currentFiles);
  if (selectedIndex >= currentFiles.size())
    selectedIndex = currentFiles.empty() ? 0 : currentFiles.size() - 1;
  if (activeTabIndex < tabs.size())
    tabs[activeTabIndex].currentFiles = currentFiles;
}

void FileManager::archiveEnterChild(const ArchiveMember& member) {
  if (!member.isDir)
    return;
  archivePrefix = member.path;
  multiSelection.clear();
  selectedIndex = 0;
  scrollOffset = 0;
  reloadArchiveListing();
}

void FileManager::archiveGoUp() {
  if (archivePrefix.empty()) {
    exitArchive();
    return;
  }
  archivePrefix = ArchiveBrowser::parentPrefix(archivePrefix);
  multiSelection.clear();
  selectedIndex = 0;
  scrollOffset = 0;
  reloadArchiveListing();
}

bool FileManager::blockInArchive() {
  if (!isArchiveMode)
    return false;
  setStatus("Archive view is read-only (e: extract, E: extract all)");
  return true;
}

bool FileManager::isMainThread() const {
  return std::this_thread::get_id() == mainThreadId;
}

FileManager::FileManager(const std::string& startPath, const std::string& chooserFilePath,
            const std::string& cwdFilePath)
    : selectedIndex(0), scrollOffset(0), chooserFile(chooserFilePath), cwdFile(cwdFilePath),
      winPinned(nullptr), winParent(nullptr), winCurrent(nullptr), winPreview(nullptr),
      previewScrollOffset(0), previewDirTotalEntries(0), previewTotalLines(0),
      lastPreviewScrolledPath("") {
  mainThreadId = std::this_thread::get_id();
  // Reverting a copy trashes the duplicate rather than deleting it outright.
  undoHistory.setTrashFn([this](const fs::path& p) { return moveToTrash(p); });
  showHidden = configShowHidden;
  hidePreview = configHidePreview;
  hideParent = configHideParent;
  hidePinned = configHidePinned;
  if (configSortMode == "size")
    sortMode = SortMode::SIZE;
  else if (configSortMode == "date")
    sortMode = SortMode::DATE;
  else
    sortMode = SortMode::NAME;

  if (configViewMode == "grid" || configViewMode == "horizontal")
    viewMode = ViewMode::VIEW_GRID;
  else
    viewMode = ViewMode::VIEW_COLUMNS;

  setlocale(LC_ALL, "");
  loadPins();
  loadCustomMacros();

  sizeWorker = std::thread(&FileManager::processSizeQueue, this);
  previewWorker = std::thread(&FileManager::processPreviewWorker, this);
  gitWorker = std::thread(&FileManager::processGitStatusWorker, this);
  // A small pool keeps the grid view filling in parallel instead of one
  // thumbnail subprocess at a time.
  const int GRID_WORKER_COUNT = 3;
  for (int i = 0; i < GRID_WORKER_COUNT; ++i) {
    gridThumbnailWorkers.emplace_back(&FileManager::processGridThumbnailWorker, this);
  }
  initInotify();

  std::string targetSelection = "";
  if (!startPath.empty()) {
    std::string pathStr = startPath;
    if (pathStr == "~") {
      const char* home = getenv("HOME");
      if (home)
        pathStr = home;
    } else if (pathStr.rfind("~/", 0) == 0) {
      const char* home = getenv("HOME");
      if (home)
        pathStr = std::string(home) + pathStr.substr(1);
    }
    std::error_code ec;
    fs::path p = fs::u8path(pathStr);
    if (fs::exists(p, ec)) {
      if (fs::is_directory(p, ec)) {
        currentPath = fs::canonical(p, ec);
        if (ec)
          currentPath = fs::absolute(p);
      } else {
        targetSelection = p.filename().string();
        fs::path parent = p.parent_path();
        if (parent.empty())
          parent = ".";
        currentPath = fs::canonical(parent, ec);
        if (ec)
          currentPath = fs::absolute(parent);
      }
    } else {
      fs::path parent = p.parent_path();
      if (!parent.empty() && fs::is_directory(parent, ec)) {
        targetSelection = p.filename().string();
        currentPath = fs::canonical(parent, ec);
        if (ec)
          currentPath = fs::absolute(parent);
      }
    }
  }

  if (currentPath.empty()) {
    try {
      currentPath = fs::current_path();
    } catch (...) {
      const char* home = getenv("HOME");
      if (home) {
        currentPath = fs::path(home);
      } else {
        currentPath = fs::path("/");
      }
    }
  }

  syncProcessWorkingDir(currentPath);
  loadDirectory(currentPath, currentFiles);
  loadParent();

  if (!targetSelection.empty()) {
    for (size_t i = 0; i < currentFiles.size(); ++i) {
      if (currentFiles[i].path.filename().string() == targetSelection) {
        selectedIndex = i;
        break;
      }
    }
  }

  Tab defTab;
  defTab.currentPath = currentPath;
  defTab.selectedIndex = selectedIndex;
  defTab.scrollOffset = 0;
  defTab.isSearching = false;
  defTab.isTrashMode = false;
  defTab.isDiskUsageMode = false;
  defTab.multiSelection = {};
  tabs.push_back(defTab);
  activeTabIndex = 0;
  tabs[activeTabIndex].currentFiles = currentFiles;
  mainThreadId = std::this_thread::get_id();

  pluginManager.init(this);

  initscr();
  cbreak();
  noecho();
  keypad(stdscr, TRUE);
  curs_set(0);
  timeout(50);
  std::cout << "\033[?2004h" << std::flush;

  // Enable mouse tracking to prevent terminal text selection override and handle mouse scroll
  mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);

  ::initColors();

  refresh();

  if (!chooserFile.empty()) {
    std::ofstream out(chooserFile, std::ios::trunc);
    setStatus("󰋚 Chooser Mode: <Enter> select, <Space>/<Tab> multi, <C> select cwd, <q> cancel");
  } else {
    auto initEndTime = std::chrono::steady_clock::now();
    double initMs =
        std::chrono::duration_cast<std::chrono::microseconds>(initEndTime - globalStartTime)
            .count() /
        1000.0;
    char startupBuf[64];
    snprintf(startupBuf, sizeof(startupBuf), "󱐌 Loaded in %.2fms", initMs);
    setStatus(startupBuf);
  }
}

FileManager::~FileManager() {
  // 1. Signal cancellation to all active background tasks
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    for (auto& task : activeTasks) {
      cancelTask(task);
    }
  }

  // 2. Join task worker threads
  std::vector<std::shared_ptr<AsyncTask>> tasksToJoin;
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    tasksToJoin = activeTasks;
  }
  for (auto& task : tasksToJoin) {
    if (task->workerThread.joinable()) {
      task->workerThread.join();
    }
  }

  stopWorker = true;
  stopGridThumbnailWorker = true;
  stopGitWorker = true;
  queueCv.notify_all();
  previewCv.notify_all();
  gridThumbnailCv.notify_all();
  gitCv.notify_all();

  cancelSearch();

  if (sizeWorker.joinable())
    sizeWorker.join();
  if (previewWorker.joinable())
    previewWorker.join();
  if (gitWorker.joinable())
    gitWorker.join();
  for (auto& worker : gridThumbnailWorkers) {
    if (worker.joinable())
      worker.join();
  }

  stopInotify = true;
  if (inotifyFd >= 0) {
    close(inotifyFd);
  }
  if (inotifyThread.joinable())
    inotifyThread.join();

  if (winPinned)
    delwin(winPinned);
  if (winParent)
    delwin(winParent);
  if (winCurrent)
    delwin(winCurrent);
  if (winPreview)
    delwin(winPreview);
  if (!cwdFile.empty()) {
    std::ofstream out(cwdFile);
    if (out.is_open()) {
      out << currentPath.string() << "\n";
      out.close();
    }
  }
  frecencyStore.save();
  clearDirectRender();
  std::error_code rmEc;
  fs::remove(PREVIEW_TEMP, rmEc);
  fs::remove(fs::temp_directory_path() / ("fyzenor_grid_tmp_" + std::to_string(getpid()) + ".png"),
             rmEc);
  std::cout << "\033[?2026l\033[?2004l" << std::flush;
  endwin();
}

uintmax_t FileManager::getCachedDirItemCount(const fs::path& dirPath) {
  std::string key = dirPath.string();
  if (key.find("/gvfs/") != std::string::npos) {
    return 0;
  }
  {
    std::lock_guard<std::mutex> lock(cacheMutex);
    auto it = dirItemCountCache.find(key);
    if (it != dirItemCountCache.end()) {
      return it->second;
    }
  }

  uintmax_t count = 0;
  std::error_code ec;
  for (auto it = fs::directory_iterator(dirPath, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::directory_iterator(); it.increment(ec)) {
    count++;
    if (count > 1000) break;
  }

  {
    std::lock_guard<std::mutex> lock(cacheMutex);
    if (dirItemCountCache.size() >= 1000) {
      dirItemCountCache.clear();
    }
    dirItemCountCache[key] = count;
  }
  return count;
}

std::string FileManager::getPinFile() {
  const char* home = getenv("HOME");
  if (home)
    return std::string(home) + "/.fm_pins";
  return ".fm_pins";
}

void FileManager::loadPins() {
  pinnedPaths.clear();
  std::ifstream f(getPinFile());
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty()) {
      try {
        if (fs::exists(line))
          pinnedPaths.push_back(line);
      } catch (...) {
      }
    }
  }
}

void FileManager::loadCustomMacros() {
  customMacros.clear();
  std::string homeDir = getenv("HOME") ? getenv("HOME") : "";
  if (homeDir.empty())
    return;

  std::string configPath = homeDir + "/.config/fyzenor/keys.toml";
  try {
    fs::create_directories(homeDir + "/.config/fyzenor");
  } catch (...) {
  }

  if (!fs::exists(configPath)) {
    std::ofstream df(configPath);
    df << "# Fyzenor Custom Keys Macro Configuration\n"
       << "# Macros allow you to execute shell command shortcuts using single keystrokes.\n"
       << "# Use single quotes for command strings in TOML.\n"
       << "# Place them under the [macros] section.\n"
       << "#   $f - expands to the currently highlighted file's absolute path\n"
       << "#   $s - expands to space-separated paths of all selected files\n\n"
       << "[macros]\n"
       << "v = 'nvim \"$f\"'\n"
       << "g = 'git status'\n"
       << "l = 'ls -la'\n";
  }

  std::ifstream f(configPath);
  if (!f.is_open())
    return;

  std::string line;
  std::string section = "";
  while (std::getline(f, line)) {
    auto first = line.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      continue;
    auto last = line.find_last_not_of(" \t\r\n");
    line = line.substr(first, last - first + 1);

    if (line.empty() || line[0] == '#')
      continue;

    if (line[0] == '[' && line.back() == ']') {
      section = line.substr(1, line.length() - 2);
      std::transform(section.begin(), section.end(), section.begin(), ::tolower);
      continue;
    }

    size_t eq = line.find('=');
    if (eq != std::string::npos && eq > 0) {
      std::string keyPart = line.substr(0, eq);
      std::string cmdPart = line.substr(eq + 1);

      auto k_first = keyPart.find_first_not_of(" \t");
      if (k_first != std::string::npos) {
        auto k_last = keyPart.find_last_not_of(" \t");
        keyPart = keyPart.substr(k_first, k_last - k_first + 1);
      }
      auto c_first = cmdPart.find_first_not_of(" \t");
      if (c_first != std::string::npos) {
        auto c_last = cmdPart.find_last_not_of(" \t");
        cmdPart = cmdPart.substr(c_first, c_last - c_first + 1);
      }

      if (!cmdPart.empty() && cmdPart.front() == '"' && cmdPart.back() == '"') {
        cmdPart = cmdPart.substr(1, cmdPart.length() - 2);
      } else if (!cmdPart.empty() && cmdPart.front() == '\'' && cmdPart.back() == '\'') {
        cmdPart = cmdPart.substr(1, cmdPart.length() - 2);
      }

      if (section == "macros") {
        if (keyPart.length() == 1 && !cmdPart.empty()) {
          int keyChar = keyPart[0];
          customMacros[keyChar] = cmdPart;
        }
      }
    }
  }
}

void FileManager::executeMacro(const std::string& rawCmd) {
  if (rawCmd.empty())
    return;

  std::string cmd = rawCmd;
  std::string currentFile = "";
  if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
    currentFile = currentFiles[selectedIndex].path.string();
  }

  size_t pos;
  while ((pos = cmd.find("$f")) != std::string::npos) {
    cmd.replace(pos, 2, "\"" + currentFile + "\"");
  }

  if (cmd.find("$s") != std::string::npos) {
    std::string selList = "";
    if (!multiSelection.empty()) {
      for (const auto& p : multiSelection) {
        selList += "\"" + p.string() + "\" ";
      }
      if (!selList.empty())
        selList.pop_back();
    } else {
      selList = "\"" + currentFile + "\"";
    }
    while ((pos = cmd.find("$s")) != std::string::npos) {
      cmd.replace(pos, 2, selList);
    }
  }

  suspendTerminal();

  std::system("clear");
  std::cout << "\033[1;36m[Fyzenor Macro] Running: " << cmd << "\033[0m\n\n";

  std::string runCmd = "cd " + escapeShellArg(currentPath.string()) + " && " + cmd;
  int code = std::system(runCmd.c_str());
  (void)code;

  std::cout << "\n\033[1;30mPress Enter to return to Fyzenor...\033[0m";
  std::cin.get();

  resumeTerminal();
  clear();
  reloadAll();
}

void FileManager::savePins() {
  std::ofstream f(getPinFile());
  for (const auto& p : pinnedPaths)
    f << p.string() << "\n";
}

void FileManager::handlePin() {
  for (const auto& p : pinnedPaths) {
    if (p == currentPath) {
      setStatus("Already pinned");
      return;
    }
  }
  pinnedPaths.push_back(currentPath);
  savePins();
  setStatus("Pinned");
}

void FileManager::handleUnpin() {
  if (pinnedPaths.empty())
    return;
  if (pinnedIndex < pinnedPaths.size()) {
    pinnedPaths.erase(pinnedPaths.begin() + pinnedIndex);
    if (pinnedIndex >= pinnedPaths.size() && pinnedIndex > 0)
      pinnedIndex--;
    savePins();
    setStatus("Unpinned");
  }
}

void FileManager::jumpToPin() {
  if (pinnedPaths.empty())
    return;
  if (pinnedIndex < pinnedPaths.size()) {
    fs::path target = pinnedPaths[pinnedIndex];
    try {
      if (!fs::exists(target)) {
        setStatus("Error: Pinned path no longer exists!");
        return;
      }
      if (!fs::is_directory(target)) {
        setStatus("Error: Pinned path is not a directory!");
        return;
      }
    } catch (...) {
      setStatus("Error: Cannot access pinned path");
      return;
    }
    changeDirectory(target, true);
    reloadAll();
    bool wasCompact = (width < 95);
    focusPinned = false;
    if (wasCompact) {
      updateLayout();
    }
    setStatus("Jumped to pin");
  }
}

bool FileManager::isCodeFile(const std::string& ext, const std::string& filename) {
  std::string lowerExt = ext;
  std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });

  static const std::set<std::string> NON_TEXT_EXTS = {
      ".pdf", ".doc", ".docx", ".odt", ".rtf", ".ppt", ".pptx", ".odp",
      ".xls", ".xlsx", ".ods", ".pyc", ".pyd", ".class", ".jar", ".war",
      ".db", ".sqlite", ".sqlite3", ".db3", ".mdb", ".accdb",
  };
  if (NON_TEXT_EXTS.count(lowerExt) || isPreviewableArchive(lowerExt, filename)) {
    return false;
  }

  return CORE_EXTS.count(lowerExt) || FRONTEND_EXTS.count(lowerExt) ||
         SCRIPTS_EXTS.count(lowerExt) || CONFIG_EXTS.count(lowerExt) ||
         DOCUMENTATION_EXTS.count(lowerExt) || isSpecialTextFilename(filename);
}

const char* FileManager::getIcon(const FileEntry& f) {
  return getFileStyle(f.name, f.extension, f.is_directory, f.is_empty_directory).icon;
}

void FileManager::sortList(std::vector<FileEntry>& list) {
  std::sort(list.begin(), list.end(), [this](const FileEntry& a, const FileEntry& b) {
    if (isDiskUsageMode) {
      uintmax_t sizeA = (a.is_directory && a.size == SIZE_CALCULATING) ? 0 : a.size;
      uintmax_t sizeB = (b.is_directory && b.size == SIZE_CALCULATING) ? 0 : b.size;
      if (sizeA != sizeB)
        return sizeA > sizeB; // Descending by size across all items
      if (a.is_directory != b.is_directory)
        return a.is_directory > b.is_directory;
      return a.name < b.name;
    }

    // 1. Always keep directories on top
    if (a.is_directory != b.is_directory) {
      return a.is_directory > b.is_directory;
    }

    // 2. Sort by Mode
    if (sortMode == SortMode::SIZE) {
      uintmax_t sizeA = (a.is_directory && a.size == SIZE_CALCULATING) ? 0 : a.size;
      uintmax_t sizeB = (b.is_directory && b.size == SIZE_CALCULATING) ? 0 : b.size;
      if (sizeA != sizeB)
        return sizeA > sizeB; // Descending
    } else if (sortMode == SortMode::DATE) {
      if (a.modified_time != b.modified_time)
        return a.modified_time > b.modified_time; // Descending (newest first)
    }

    // 3. Default: Sort by Name (Ascending)
    return a.name < b.name;
  });
}

void FileManager::loadDirectory(const fs::path& path, std::vector<FileEntry>& target) {
  cancelSearch();
  isSearching = false;
  target.clear();
  for (auto it = multiSelection.begin(); it != multiSelection.end();) {
    std::error_code ec;
    if (!fs::exists(*it, ec)) {
      it = multiSelection.erase(it);
    } else {
      ++it;
    }
  }
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection = multiSelection;
  }
  currentViewId++;

  {
    std::lock_guard<std::mutex> lock(queueMutex);
    sizeQueue.clear();
  }
  {
    std::lock_guard<std::mutex> lock(resultMutex);
    resultQueue.clear();
  }
  try {
    if (isTrashMode) {
      std::vector<fs::path> trashDirs = getAllTrashFilesPaths();
      for (const auto& trashDir : trashDirs) {
        std::error_code tEc;
        if (fs::exists(trashDir, tEc) && fs::is_directory(trashDir, tEc)) {
          for (auto it = fs::directory_iterator(
                   trashDir, fs::directory_options::skip_permission_denied, tEc);
               it != fs::directory_iterator(); it.increment(tEc)) {
            if (tEc)
              break;
            std::string fn = it->path().filename().string();
            if (!showHidden && !fn.empty() && fn.front() == '.')
              continue;
            FileEntry fe(*it);
            TrashInfo ti = getTrashInfo(it->path());
            if (!ti.originalPath.empty()) {
              fe.name = fs::path(ti.originalPath).filename().string();
              fe.extension = fs::path(ti.originalPath).extension().string();
            }
            target.push_back(fe);
          }
        }
      }
    } else {
      std::error_code dirEc;
      for (auto it =
               fs::directory_iterator(path, fs::directory_options::skip_permission_denied, dirEc);
           it != fs::directory_iterator(); it.increment(dirEc)) {
        if (dirEc)
          break;
        std::string fn = it->path().filename().string();
        if (!showHidden && !fn.empty() && fn.front() == '.')
          continue;
        target.emplace_back(*it);
      }
    }
  } catch (const std::exception& e) {
    setStatus("Error: " + std::string(e.what()));
  }

  // Check cache and only queue what's missing
  {
    std::lock_guard<std::mutex> qLock(queueMutex);
    std::lock_guard<std::mutex> cLock(cacheMutex);
    for (auto& entry : target) {
      if (entry.is_directory) {
        if (entry.path.string().find("/gvfs/") != std::string::npos) {
          entry.size = 0;
          continue;
        }
        auto it = dirSizeCache.find(entry.path.string());
        if (it != dirSizeCache.end()) {
          entry.size = it->second;
        } else {
          if (sortMode == SortMode::SIZE || isDiskUsageMode) {
            entry.size = SIZE_CALCULATING;
            sizeQueue.push_back({entry.path, currentViewId.load()});
          } else {
            entry.size = 0;
          }
        }
      }
    }
  }

  // Initial Sort
  sortList(target);

  queueCv.notify_one();
}

void FileManager::adjustLeftPane() {
  if (isDualPaneMode)
    return;
  if (hideParent && hidePinned)
    return;

  int splitOff = dualPaneSplitOffset;
  LayoutPlan lp =
      computeLayoutPlan(width, height, false, viewMode == ViewMode::VIEW_GRID, hidePinned,
                        hideParent, hidePreview, focusPinned, !parentFiles.empty(), splitOff,
                        configParentWidth, configCurrentWidth, activeTabIndex, leftTabIndex);

  if (lp.showPinned && winPinned && lp.hPinned > 0 && lp.wPinned > 0) {
    wresize(winPinned, lp.hPinned, lp.wPinned);
    mvwin(winPinned, lp.yPinned, 0);
  }
  if (lp.showParent && winParent && lp.hParent > 0 && lp.wParent > 0) {
    wresize(winParent, lp.hParent, lp.wParent);
    mvwin(winParent, lp.yParent, 0);
  }
}

void FileManager::loadParent() {
  if (isTrashMode) {
    parentFiles.clear();
    adjustLeftPane();
    return;
  }
  if (currentPath.has_parent_path() && currentPath != currentPath.parent_path()) {
    parentFiles.clear();
    try {
      std::error_code pEc;
      for (auto it = fs::directory_iterator(currentPath.parent_path(),
                                            fs::directory_options::skip_permission_denied, pEc);
           it != fs::directory_iterator(); it.increment(pEc)) {
        if (pEc)
          break;
        std::string fn = it->path().filename().string();
        if (!showHidden && !fn.empty() && fn.front() == '.')
          continue;
        parentFiles.emplace_back(*it);
      }
    } catch (...) {
    }
    // Standard sort for parent to keep it stable
    std::sort(parentFiles.begin(), parentFiles.end(), [](const FileEntry& a, const FileEntry& b) {
      if (a.is_directory != b.is_directory)
        return a.is_directory > b.is_directory;
      return a.name < b.name;
    });
  } else {
    parentFiles.clear();
  }
  adjustLeftPane();
}

void FileManager::suspendTerminal() {
  clearDirectRender();
  std::cout << "\033[?2026l\033[?2004l" << std::flush;
  def_prog_mode();
  endwin();
}

void FileManager::resumeTerminal() {
  reset_prog_mode();
  updateLayout();
  refresh();
  std::cout << "\033[?2004h" << std::flush;
  timeout(50);
}

FileManager::LayoutPlan FileManager::computeLayoutPlan(
    int termW, int termH, bool dualPane, bool isGrid, bool hidePinnedOpt, bool hideParentOpt,
    bool hidePreviewOpt, bool focusPinnedOpt, bool hasParentFiles, int& dualSplitOffset,
    double parentRatio, double currentRatio, size_t activeTabIdx, size_t leftTabIdx) {
  LayoutPlan lp;
  lp.termH = std::max(4, termH);
  lp.termW = std::max(12, termW);
  lp.paneH = std::max(1, lp.termH - 2);
  lp.dualPane = dualPane;

  if (dualPane) {
    // Collapse dual-pane to active pane when too narrow for two legible columns
    if (lp.termW < 40) {
      bool leftActive = (activeTabIdx == leftTabIdx);
      lp.showCurrent = leftActive;
      lp.showPreview = !leftActive;
      lp.wCurrent = leftActive ? lp.termW : 0;
      lp.xCurrent = 0;
      lp.wPreview = leftActive ? 0 : lp.termW;
      lp.xPreview = 0;
      return lp;
    }
    int minCols = std::min(20, lp.termW / 2);
    int w1 = lp.termW / 2 + dualSplitOffset;
    if (w1 < minCols) {
      w1 = minCols;
      dualSplitOffset = w1 - lp.termW / 2;
    }
    if (w1 > lp.termW - minCols) {
      w1 = lp.termW - minCols;
      dualSplitOffset = w1 - lp.termW / 2;
    }
    lp.showCurrent = true;
    lp.showPreview = true;
    lp.wCurrent = std::max(1, w1);
    lp.xCurrent = 0;
    lp.wPreview = std::max(1, lp.termW - lp.wCurrent);
    lp.xPreview = std::min(lp.wCurrent, lp.termW - 1);
    return lp;
  }

  // Responsive breakpoints for small terminals without overriding user preferences
  bool effHidePinned = hidePinnedOpt;
  bool effHideParent = hideParentOpt;
  bool effHidePreview = hidePreviewOpt || isGrid;

  if (lp.termW < 58) {
    // Ultra-compact: single focused pane gets full width
    if (focusPinnedOpt && !hidePinnedOpt) {
      lp.showPinned = true;
      lp.wPinned = lp.termW;
      lp.hPinned = lp.paneH;
      lp.yPinned = 1;
      lp.showCurrent = false;
      lp.showParent = false;
      lp.showPreview = false;
      return lp;
    }
    effHidePinned = true;
    effHideParent = true;
    effHidePreview = true;
  } else if (lp.termW < 95) {
    // Compact 2-pane mode: hide sidebar unless user tabbed into Pinned
    if (focusPinnedOpt && !hidePinnedOpt) {
      effHideParent = true;
      effHidePreview = true;
    } else {
      effHidePinned = true;
      effHideParent = true;
    }
  }

  int wLeft = 0;
  if (!effHidePinned || !effHideParent) {
    int desiredLeft = static_cast<int>(lp.termW * parentRatio);
    int minLeft = (lp.termW >= 95) ? 18 : 20;
    wLeft = std::clamp(std::max(minLeft, desiredLeft), 1, lp.termW - 20);
  }

  int wPreview = 0;
  if (!effHidePreview) {
    if (effHidePinned && effHideParent) {
      // Compact 2-pane mode (~52% current / ~48% preview)
      wPreview = std::max(16, (lp.termW * 48) / 100);
    } else {
      wPreview = std::max(0, lp.termW - wLeft - static_cast<int>(lp.termW * currentRatio));
    }
  }

  int wCurrent = lp.termW - wLeft - wPreview;
  int minCurrent = (lp.termW >= 40) ? 24 : 1;
  if (wCurrent < minCurrent) {
    int deficit = minCurrent - wCurrent;
    int takePreview = std::min(wPreview, deficit);
    wPreview -= takePreview;
    deficit -= takePreview;
    int takeLeft = std::min(wLeft, deficit);
    wLeft -= takeLeft;
    wCurrent = std::max(1, lp.termW - wLeft - wPreview);
  }

  if (wLeft > 0 && (!effHidePinned || !effHideParent)) {
    if (effHidePinned) {
      lp.showParent = true;
      lp.wParent = wLeft;
      lp.hParent = lp.paneH;
      lp.yParent = 1;
    } else if (effHideParent || lp.paneH < 7) {
      lp.showPinned = true;
      lp.wPinned = wLeft;
      lp.hPinned = lp.paneH;
      lp.yPinned = 1;
    } else if (!hasParentFiles) {
      lp.showPinned = true;
      lp.wPinned = wLeft;
      lp.hPinned = lp.paneH;
      lp.yPinned = 1;
      lp.showParent = true;
      lp.wParent = wLeft;
      lp.hParent = 1;
      lp.yParent = std::max(1, lp.termH - 1);
    } else {
      lp.showPinned = true;
      lp.showParent = true;
      lp.wPinned = wLeft;
      lp.wParent = wLeft;
      lp.hPinned = std::max(3, lp.paneH / 3);
      lp.hParent = std::max(3, lp.paneH - lp.hPinned);
      if (lp.hPinned + lp.hParent > lp.paneH) {
        lp.hPinned = std::max(1, lp.paneH - lp.hParent);
      }
      lp.yPinned = 1;
      lp.yParent = 1 + lp.hPinned;
    }
  }

  lp.showCurrent = (wCurrent > 0);
  lp.wCurrent = wCurrent;
  lp.xCurrent = wLeft;
  lp.showPreview = (wPreview > 0);
  lp.wPreview = wPreview;
  lp.xPreview = wLeft + wCurrent;
  return lp;
}

void FileManager::updateLayout() {
  endwin();
  refresh();
  clear();
  getmaxyx(stdscr, height, width);

  LayoutPlan lp = computeLayoutPlan(
      width, height, isDualPaneMode, viewMode == ViewMode::VIEW_GRID, hidePinned, hideParent,
      hidePreview, focusPinned, !parentFiles.empty(), dualPaneSplitOffset, configParentWidth,
      configCurrentWidth, activeTabIndex, leftTabIndex);

  height = lp.termH;
  width = lp.termW;

  if (winPinned) {
    delwin(winPinned);
    winPinned = nullptr;
  }
  if (winParent) {
    delwin(winParent);
    winParent = nullptr;
  }
  if (winCurrent) {
    delwin(winCurrent);
    winCurrent = nullptr;
  }
  if (winPreview) {
    delwin(winPreview);
    winPreview = nullptr;
  }

  if (lp.showPinned && lp.wPinned > 0 && lp.hPinned > 0) {
    winPinned = newwin(lp.hPinned, lp.wPinned, lp.yPinned, 0);
  }
  if (lp.showParent && lp.wParent > 0 && lp.hParent > 0) {
    winParent = newwin(lp.hParent, lp.wParent, lp.yParent, 0);
  }
  if (lp.showCurrent && lp.wCurrent > 0) {
    winCurrent = newwin(lp.paneH, lp.wCurrent, 1, lp.xCurrent);
  }
  if (lp.showPreview && lp.wPreview > 0) {
    winPreview = newwin(lp.paneH, lp.wPreview, 1, lp.xPreview);
  }

  refresh();
}

void FileManager::toggleViewMode() {
  clearDirectRender();
  if (viewMode == ViewMode::VIEW_COLUMNS) {
    if (isDualPaneMode) {
      isDualPaneMode = false;
      focusLeftPane = true;
    }
    viewMode = ViewMode::VIEW_GRID;
    setStatus("Switched to 2D Grid View");
  } else {
    viewMode = ViewMode::VIEW_COLUMNS;
    setStatus("Switched to Miller Columns View");
  }
  updateLayout();
  reloadAll();
}

void FileManager::setStatus(const std::string& msg) {
  std::lock_guard<std::mutex> lock(statusMutex);
  statusMessage = msg;
  statusTime = std::chrono::steady_clock::now();
}

void FileManager::toggleSelection(bool advance) {
  if (currentFiles.empty())
    return;
  if (selectedIndex >= currentFiles.size())
    selectedIndex = currentFiles.size() - 1;

  fs::path p = currentFiles[selectedIndex].path;
  bool isNowSelected = false;
  if (multiSelection.count(p)) {
    multiSelection.erase(p);
    isNowSelected = false;
  } else {
    multiSelection.insert(p);
    isNowSelected = true;
  }

  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection = multiSelection;
  }

  std::string actionName = isNowSelected ? "Selected" : "Deselected";
  std::string countStr = " (" + std::to_string(multiSelection.size()) + " selected)";
  setStatus(actionName + " " + p.filename().string() + countStr);

  if (advance && selectedIndex < currentFiles.size() - 1) {
    selectedIndex++;
    if (activeTabIndex < tabs.size()) {
      tabs[activeTabIndex].selectedIndex = selectedIndex;
    }
  }
}

void FileManager::selectAll() {
  for (const auto& f : currentFiles)
    multiSelection.insert(f.path);
  if (activeTabIndex < tabs.size()) {
    tabs[activeTabIndex].multiSelection = multiSelection;
  }
  setStatus("Selected all (" + std::to_string(multiSelection.size()) + " items)");
}

void FileManager::clearSelection() {
  if (!multiSelection.empty()) {
    multiSelection.clear();
    if (activeTabIndex < tabs.size()) {
      tabs[activeTabIndex].multiSelection.clear();
    }
    setStatus("Cleared selection");
  } else if (!clipboard.paths.empty()) {
    clipboard.paths.clear();
    setStatus("Cleared clipboard selection");
  } else {
    setStatus("Nothing to clear");
  }
}

void FileManager::toggleSort() {
  if (isDiskUsageMode) {
    isDiskUsageMode = false;
  }

  fs::path targetPath;
  if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
    targetPath = currentFiles[selectedIndex].path;
  }

  if (sortMode == SortMode::NAME) {
    sortMode = SortMode::SIZE;
    setStatus("Sorted by Size (Desc)");
    reloadAll();
  } else if (sortMode == SortMode::SIZE) {
    sortMode = SortMode::DATE;
    setStatus("Sorted by Date (Desc)");
    sortList(currentFiles);
  } else {
    sortMode = SortMode::NAME;
    setStatus("Sorted by Name");
    sortList(currentFiles);
  }

  // Keep hover selection on the exact same item
  if (!targetPath.empty()) {
    for (size_t i = 0; i < currentFiles.size(); ++i) {
      if (currentFiles[i].path == targetPath) {
        selectedIndex = i;
        break;
      }
    }
    int visibleH = height - 4;
    if (visibleH > 0) {
      if (selectedIndex < scrollOffset) {
        scrollOffset = selectedIndex;
      } else if (selectedIndex >= scrollOffset + visibleH) {
        scrollOffset = selectedIndex - visibleH + 1;
      }
    }
  }
}

void FileManager::toggleDiskUsageMode() {
  isDiskUsageMode = !isDiskUsageMode;
  if (isDiskUsageMode) {
    savedSortModeBeforeDiskUsage = sortMode;
    sortMode = SortMode::SIZE;

    // Queue any directory sizes not yet in cache
    {
      std::lock_guard<std::mutex> qLock(queueMutex);
      std::lock_guard<std::mutex> cLock(cacheMutex);
      for (auto& entry : currentFiles) {
        if (entry.is_directory) {
          if (entry.path.string().find("/gvfs/") != std::string::npos) {
            entry.size = 0;
            continue;
          }
          auto it = dirSizeCache.find(entry.path.string());
          if (it != dirSizeCache.end()) {
            entry.size = it->second;
          } else {
            entry.size = SIZE_CALCULATING;
            sizeQueue.push_back({entry.path, currentViewId.load()});
          }
        }
      }
    }
    queueCv.notify_one();

    sortList(currentFiles);
    selectedIndex = 0;
    scrollOffset = 0;
    setStatus("󰈐 Disk Usage Mode: ON (ncdu/gdu bar graphs)");
  } else {
    sortMode = savedSortModeBeforeDiskUsage;
    sortList(currentFiles);
    selectedIndex = 0;
    scrollOffset = 0;
    setStatus("Disk Usage Mode: OFF");
  }
}

void FileManager::syncProcessWorkingDir(const fs::path& p) {
  if (p.empty() || isTrashMode || p.string().find("trash://") == 0) {
    const char* home = std::getenv("HOME");
    std::error_code ec;
    fs::path fallback = (home && fs::exists(home, ec)) ? fs::path(home) : fs::path("/");
    ::chdir(fallback.c_str());
    fs::current_path(fallback, ec);
    return;
  }
  std::error_code ec;
  if (fs::exists(p, ec) && fs::is_directory(p, ec)) {
    ::chdir(p.c_str());
    fs::current_path(p, ec);
    // Single choke point for frecency tracking (covers cd, back/forward and the
    // initial directory); deduplicated so reloads do not inflate the rank.
    if (configFrecency && p != lastFrecencyPath) {
      frecencyStore.add(p);
      lastFrecencyPath = p;
    }
  } else {
    ensureValidCurrentPath();
  }
}

bool FileManager::ensureValidCurrentPath() {
  if (isArchiveMode)
    return false; // virtual archive paths are not real directories
  std::error_code ec;
  bool pathChanged = false;

  // 1. Recover OS process working directory immediately if it has been deleted / unlinked
  char cwdBuf[4096];
  if (getcwd(cwdBuf, sizeof(cwdBuf)) == nullptr) {
    const char* home = std::getenv("HOME");
    fs::path safeDir = (home && fs::exists(home, ec) && fs::is_directory(home, ec))
                           ? fs::path(home)
                           : fs::path("/");
    ::chdir(safeDir.c_str());
    fs::current_path(safeDir, ec);
  }

  // 2. Validate all tabs to ensure their paths still exist on disk
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (tabs[i].isTrashMode)
      continue;
    if (!fs::exists(tabs[i].currentPath, ec) || !fs::is_directory(tabs[i].currentPath, ec)) {
      fs::path validPath = tabs[i].currentPath.parent_path();
      while (!validPath.empty() &&
             (!fs::exists(validPath, ec) || !fs::is_directory(validPath, ec)) &&
             validPath != validPath.parent_path()) {
        validPath = validPath.parent_path();
      }
      if (validPath.empty() || !fs::exists(validPath, ec) || !fs::is_directory(validPath, ec)) {
        const char* home = std::getenv("HOME");
        validPath = (home && fs::exists(home, ec) && fs::is_directory(home, ec)) ? fs::path(home)
                                                                                 : fs::path("/");
      }
      tabs[i].currentPath = validPath;
      tabs[i].selectedIndex = 0;
      tabs[i].scrollOffset = 0;
      tabs[i].currentFiles.clear();
      if (i == activeTabIndex) {
        pathChanged = true;
      }
    }
  }

  // 3. Validate active currentPath
  if (!isTrashMode && (!fs::exists(currentPath, ec) || !fs::is_directory(currentPath, ec))) {
    fs::path validPath = currentPath.parent_path();
    while (!validPath.empty() &&
           (!fs::exists(validPath, ec) || !fs::is_directory(validPath, ec)) &&
           validPath != validPath.parent_path()) {
      validPath = validPath.parent_path();
    }
    if (validPath.empty() || !fs::exists(validPath, ec) || !fs::is_directory(validPath, ec)) {
      const char* home = std::getenv("HOME");
      validPath = (home && fs::exists(home, ec) && fs::is_directory(home, ec)) ? fs::path(home)
                                                                               : fs::path("/");
    }
    currentPath = validPath;
    if (activeTabIndex < tabs.size()) {
      tabs[activeTabIndex].currentPath = currentPath;
      tabs[activeTabIndex].selectedIndex = 0;
      tabs[activeTabIndex].scrollOffset = 0;
    }
    pathChanged = true;
  }

  // 4. Sync OS process current working directory
  if (!isTrashMode && fs::exists(currentPath, ec) && fs::is_directory(currentPath, ec)) {
    ::chdir(currentPath.c_str());
    fs::current_path(currentPath, ec);
  }

  if (pathChanged) {
    selectedIndex = 0;
    scrollOffset = 0;
    multiSelection.clear();

    clearDirectRender();
    requestID++;
    requestedPath = "";
    {
      std::lock_guard<std::mutex> lock(previewMutex);
      nextPreviewJob = nullptr;
      cachedPath = "";
      cachedBase64 = "";
      cachedTextLines.clear();
      imageReady = false;
    }

    loadDirectory(currentPath, currentFiles);
    loadParent();
    tabs[activeTabIndex].currentFiles = currentFiles;
    if (isDualPaneMode) {
      size_t inactiveIdx = (activeTabIndex == leftTabIndex) ? rightTabIndex : leftTabIndex;
      if (inactiveIdx < tabs.size()) {
        tabs[inactiveIdx].currentFiles.clear();
      }
    }
    updateInotifyWatches();
    setStatus("Current directory was removed; navigated up to " + currentPath.string());
    clearok(curscr, TRUE);
    redrawwin(stdscr);
    return true;
  }

  return false;
}

void FileManager::reloadAll() {
  if (isArchiveMode) {
    reloadArchiveListing();
    return;
  }
  if (ensureValidCurrentPath())
    return;
  {
    std::lock_guard<std::mutex> lock(cacheMutex);
    dirItemCountCache.clear();
  }
  loadDirectory(currentPath, currentFiles);
  loadParent();
  tabs[activeTabIndex].currentFiles = currentFiles;
  if (isDualPaneMode) {
    size_t inactiveIdx = (activeTabIndex == leftTabIndex) ? rightTabIndex : leftTabIndex;
    if (inactiveIdx < tabs.size()) {
      tabs[inactiveIdx].currentFiles.clear();
    }
  }
  updateInotifyWatches();
  requestGitStatus();
}

void FileManager::toggleHidden() {
  showHidden = !showHidden;
  reloadAll();
  setStatus(showHidden ? "Showing hidden" : "Hidden masked");
}

void FileManager::toggleDualPaneMode() {
  clearDirectRender();
  isDualPaneMode = !isDualPaneMode;
  if (isDualPaneMode) {
    if (viewMode == ViewMode::VIEW_GRID) {
      viewMode = ViewMode::VIEW_COLUMNS;
    }
    if (tabs.size() < 2) {
      Tab newTab;
      newTab.currentPath = currentPath;
      newTab.selectedIndex = 0;
      newTab.scrollOffset = 0;
      newTab.isSearching = false;
      newTab.isTrashMode = false;
      newTab.isDiskUsageMode = false;
      newTab.multiSelection = {};
      newTab.currentFiles = {};
      tabs.push_back(newTab);
    }
    leftTabIndex = activeTabIndex;
    if (leftTabIndex == 0) {
      rightTabIndex = 1;
    } else {
      rightTabIndex = 0;
    }
    focusLeftPane = (activeTabIndex == leftTabIndex);
    size_t inactiveIdx = focusLeftPane ? rightTabIndex : leftTabIndex;
    loadInactiveTabDirectoryIfNeeded(inactiveIdx);
    setStatus("Entered dual-pane mode");
  } else {
    setStatus("Exited dual-pane mode");
  }
  updateLayout();
  reloadAll();
}

void FileManager::createTab() {
  if (tabs.size() >= 10) {
    setStatus("Maximum 10 tabs allowed");
    return;
  }
  tabs[activeTabIndex].currentPath = currentPath;
  tabs[activeTabIndex].selectedIndex = selectedIndex;
  tabs[activeTabIndex].scrollOffset = scrollOffset;
  tabs[activeTabIndex].gridScrollRow = gridScrollRow;
  tabs[activeTabIndex].viewMode = viewMode;
  tabs[activeTabIndex].isSearching = isSearching;
  tabs[activeTabIndex].isTrashMode = isTrashMode;
  tabs[activeTabIndex].isDiskUsageMode = isDiskUsageMode;
  tabs[activeTabIndex].multiSelection = multiSelection;
  tabs[activeTabIndex].currentFiles = currentFiles;

  Tab newTab;
  newTab.currentPath = currentPath;
  newTab.selectedIndex = selectedIndex;
  newTab.scrollOffset = scrollOffset;
  newTab.gridScrollRow = 0;
  newTab.viewMode = viewMode;
  newTab.isSearching = false;
  newTab.isTrashMode = false;
  newTab.isDiskUsageMode = false;
  newTab.multiSelection = {};
  newTab.currentFiles = {};

  clearDirectRender();
  tabs.push_back(newTab);
  activeTabIndex = tabs.size() - 1;

  reloadAll();
  onTabSwitched();
  setStatus("Tab created");
}

void FileManager::closeTab() {
  clearDirectRender();
  if (tabs.size() <= 1) {
    setStatus("Cannot close the last tab");
    return;
  }

  if (isDualPaneMode && tabs.size() <= 2) {
    isDualPaneMode = false;
    setStatus("Exited dual-pane mode (need at least 2 tabs)");
  }

  tabs.erase(tabs.begin() + activeTabIndex);
  if (activeTabIndex >= tabs.size()) {
    activeTabIndex = tabs.size() - 1;
  }

  if (isDualPaneMode) {
    leftTabIndex = activeTabIndex;
    if (leftTabIndex == 0) {
      rightTabIndex = 1;
    } else {
      rightTabIndex = 0;
    }
    focusLeftPane = (activeTabIndex == leftTabIndex);
  }

  currentPath = tabs[activeTabIndex].currentPath;
  selectedIndex = tabs[activeTabIndex].selectedIndex;
  scrollOffset = tabs[activeTabIndex].scrollOffset;
  gridScrollRow = tabs[activeTabIndex].gridScrollRow;
  viewMode = tabs[activeTabIndex].viewMode;
  isSearching = tabs[activeTabIndex].isSearching;
  isTrashMode = tabs[activeTabIndex].isTrashMode;
  currentFiles = tabs[activeTabIndex].currentFiles;

  updateLayout();
  auto savedSelection = tabs[activeTabIndex].multiSelection;
  reloadAll();
  multiSelection = savedSelection;
  if (!isDualPaneMode) {
    setStatus("Tab closed");
  }
}

void FileManager::switchTab(size_t index) {
  if (index >= tabs.size() || index == activeTabIndex)
    return;
  if (isArchiveMode)
    exitArchive();
  clearDirectRender();

  tabs[activeTabIndex].currentPath = currentPath;
  tabs[activeTabIndex].selectedIndex = selectedIndex;
  tabs[activeTabIndex].scrollOffset = scrollOffset;
  tabs[activeTabIndex].gridScrollRow = gridScrollRow;
  tabs[activeTabIndex].viewMode = viewMode;
  tabs[activeTabIndex].isSearching = isSearching;
  tabs[activeTabIndex].isTrashMode = isTrashMode;
  tabs[activeTabIndex].isDiskUsageMode = isDiskUsageMode;
  tabs[activeTabIndex].multiSelection = multiSelection;
  tabs[activeTabIndex].currentFiles = currentFiles;

  activeTabIndex = index;
  currentPath = tabs[activeTabIndex].currentPath;
  selectedIndex = tabs[activeTabIndex].selectedIndex;
  scrollOffset = tabs[activeTabIndex].scrollOffset;
  gridScrollRow = tabs[activeTabIndex].gridScrollRow;
  viewMode = tabs[activeTabIndex].viewMode;
  isSearching = tabs[activeTabIndex].isSearching;
  isTrashMode = tabs[activeTabIndex].isTrashMode;
  isDiskUsageMode = tabs[activeTabIndex].isDiskUsageMode;
  currentFiles = tabs[activeTabIndex].currentFiles;

  updateLayout();
  auto savedSelection = tabs[activeTabIndex].multiSelection;
  reloadAll();
  multiSelection = savedSelection;

  onTabSwitched();
}

void FileManager::onTabSwitched() {
  if (!isDualPaneMode)
    return;
  if (focusLeftPane) {
    if (activeTabIndex == rightTabIndex) {
      rightTabIndex = leftTabIndex;
    }
    leftTabIndex = activeTabIndex;
  } else {
    if (activeTabIndex == leftTabIndex) {
      leftTabIndex = rightTabIndex;
    }
    rightTabIndex = activeTabIndex;
  }
}

void FileManager::loadInactiveTabDirectoryIfNeeded(size_t inactiveIdx) {
  if (inactiveIdx >= tabs.size())
    return;
  if (tabs[inactiveIdx].currentFiles.empty()) {
    try {
      std::vector<FileEntry> tempFiles;
      for (const auto& entry : fs::directory_iterator(
               tabs[inactiveIdx].currentPath, fs::directory_options::skip_permission_denied)) {
        std::string fn = entry.path().filename().string();
        if (!showHidden && !fn.empty() && fn.front() == '.')
          continue;
        tempFiles.emplace_back(entry);
      }
      sortList(tempFiles);
      tabs[inactiveIdx].currentFiles = tempFiles;
    } catch (...) {
      tabs[inactiveIdx].currentFiles.clear();
    }
  }
}

void FileManager::goUp() {
  if (isArchiveMode) {
    archiveGoUp();
    return;
  }
  if (isSearching) {
    clearDirectRender();
    cancelSearch();
    isSearching = false;
    reloadAll();
    selectedIndex = 0;
    scrollOffset = 0;
    setStatus("Search cleared");
    return;
  }
  if (currentPath.has_parent_path() && currentPath != currentPath.parent_path()) {
    clearDirectRender();
    fs::path oldDir = currentPath;
    changeDirectory(currentPath.parent_path(), true, oldDir);
  }
}

void FileManager::handleRefresh() {
  clearDirectRender();
  ::initColors();
  {
    std::lock_guard<std::mutex> lock(cacheMutex);
    dirSizeCache.clear();
    dirItemCountCache.clear();
  }
  {
    std::lock_guard<std::mutex> lock(previewMutex);
    requestID++;
    cachedPath = "";
    requestedPath = "";
    cachedTextLines.clear();
    cachedBase64 = "";
    sessionImageCache.clear();
    sessionImageCacheKeys.clear();
  }
  {
    std::lock_guard<std::mutex> tLock(gridThumbnailMutex);
    gridThumbnailMap.clear();
    gridThumbnailQueue.clear();
    gridThumbnailPending.clear();
  }
  clearok(curscr, TRUE);
  redrawwin(stdscr);
  reloadAll();
  setStatus("Refreshed theme & screen");
}

uintmax_t FileManager::resolveEntrySize(const FileEntry& entry, bool* outIsCalculating) {
  if (outIsCalculating) {
    *outIsCalculating = false;
  }
  if (!entry.is_directory) {
    return entry.size;
  }
  if (entry.path.string().find("/gvfs/") != std::string::npos) {
    return 0;
  }
  if (entry.size != SIZE_CALCULATING) {
    return entry.size;
  }
  std::lock_guard<std::mutex> cLock(cacheMutex);
  auto it = dirSizeCache.find(entry.path.string());
  if (it != dirSizeCache.end()) {
    return it->second;
  }
  if (outIsCalculating) {
    *outIsCalculating = true;
  }
  return 0;
}

