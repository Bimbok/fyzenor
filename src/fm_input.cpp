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

void FileManager::openFile() {
  if (currentFiles.empty())
    return;

  // Archive members are virtual paths: handle them before any on-disk checks,
  // because a member name may also happen to exist as a real file/directory.
  if (isArchiveMode) {
    if (selectedIndex < currentFiles.size()) {
      const auto& file = currentFiles[selectedIndex];
      if (file.is_directory) {
        ArchiveMember member;
        member.path = file.path.string();
        member.isDir = true;
        archiveEnterChild(member);
      }
    }
    return;
  }

  std::vector<fs::path> pathsToOpen;
  if (!multiSelection.empty()) {
    for (const auto& file : currentFiles) {
      if (multiSelection.count(file.path)) {
        pathsToOpen.push_back(file.path);
      }
    }
    for (const auto& p : multiSelection) {
      if (std::find(pathsToOpen.begin(), pathsToOpen.end(), p) == pathsToOpen.end()) {
        pathsToOpen.push_back(p);
      }
    }
  } else if (selectedIndex < currentFiles.size()) {
    pathsToOpen.push_back(currentFiles[selectedIndex].path);
  }

  if (pathsToOpen.empty())
    return;

  if (!chooserFile.empty()) {
    if (multiSelection.empty() && pathsToOpen.size() == 1 && fs::is_directory(pathsToOpen[0])) {
      clearDirectRender();
      isSearching = false;
      changeDirectory(pathsToOpen[0], true);
      return;
    }
    std::ofstream out(chooserFile);
    if (out.is_open()) {
      for (const auto& p : pathsToOpen) {
        out << fs::absolute(p).string() << "\n";
      }
      out.close();
    }
    shouldExit = true;
    return;
  }

  if (pathsToOpen.size() == 1 && fs::is_directory(pathsToOpen[0])) {
    clearDirectRender();
    isSearching = false;
    changeDirectory(pathsToOpen[0], true);
    return;
  }

  // Enter a supported archive as if it were a directory.
  if (pathsToOpen.size() == 1 && !fs::is_directory(pathsToOpen[0])) {
    const fs::path& candidate = pathsToOpen[0];
    std::string ext = candidate.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (isPreviewableArchive(ext, candidate.filename().string()) && enterArchive(candidate))
      return;
  }

  std::vector<fs::path> mediaFiles;
  std::vector<fs::path> codeFiles;
  std::vector<fs::path> otherFiles;

  for (const auto& p : pathsToOpen) {
    if (fs::is_directory(p))
      continue;
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    bool isKnownBinary =
        isPreviewableArchive(ext, p.filename().string()) ||
        (ext == ".pdf" || ext == ".doc" || ext == ".docx" || ext == ".xls" || ext == ".xlsx" ||
         ext == ".ppt" || ext == ".pptx" || ext == ".epub" || ext == ".odt" || ext == ".ods" ||
         ext == ".odp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" ||
         ext == ".webp" || ext == ".bmp" || ext == ".ico" || ext == ".exe" || ext == ".dll" ||
         ext == ".so" || ext == ".o" || ext == ".a" || ext == ".bin" || ext == ".iso" ||
         ext == ".dmg" || ext == ".wasm" || ext == ".pt" || ext == ".pth" ||
         ext == ".safetensors" || ext == ".onnx" || ext == ".gguf");

    if (VIDEO_EXTS.count(ext) || AUDIO_EXTS.count(ext)) {
      if (isCommandAvailable("mpv")) {
        mediaFiles.push_back(p);
      } else {
        otherFiles.push_back(p);
      }
    } else if (isKnownBinary) {
      otherFiles.push_back(p);
    } else if (isCodeFile(ext, p.filename().string()) || !is_binary_file(p.string())) {
      codeFiles.push_back(p);
    } else {
      otherFiles.push_back(p);
    }
  }

  if (mediaFiles.empty() && codeFiles.empty() && otherFiles.empty()) {
    const auto& file = currentFiles[selectedIndex];
    if (file.is_directory) {
      clearDirectRender();
      changeDirectory(file.path, true);
      selectedIndex = 0;
      scrollOffset = 0;
      isSearching = false;
      reloadAll();
    }
    return;
  }

  bool needsSuspension = !codeFiles.empty() || !mediaFiles.empty();
  if (needsSuspension) {
    suspendTerminal();
  }

  if (!codeFiles.empty()) {
    std::string cmd = getPreferredEditor();
    for (const auto& f : codeFiles) {
      cmd += " " + escapeShellArg(f.string());
    }
    int res = system(cmd.c_str());
    (void)res;
  }

  if (!mediaFiles.empty()) {
    std::string cmd = "mpv";
    for (const auto& f : mediaFiles) {
      cmd += " " + escapeShellArg(f.string());
    }
    cmd += " 2> /dev/null";
    int res = system(cmd.c_str());
    (void)res;
  }

  if (!otherFiles.empty()) {
    for (const auto& f : otherFiles) {
      std::string cmd;
#ifdef __APPLE__
      cmd = "open " + escapeShellArg(f.string());
#else
      cmd = "xdg-open " + escapeShellArg(f.string());
#endif
      cmd += " > /dev/null 2>&1 &";
      int res = system(cmd.c_str());
      (void)res;
    }
  }

  if (needsSuspension) {
    resumeTerminal();
  }
}

void FileManager::run() {
  updateLayout();
  requestGitStatus();
  bool needsRedraw = true;

  while (true) {
    if (g_terminationSignal != 0) {
      cwdFile.clear();
      shouldExit = true;
      return;
    }
    if (shouldExit) {
      return;
    }
    if (inotifyTriggered) {
      inotifyTriggered = false;
      if (!ensureValidCurrentPath()) {
        reloadAll();
      }
      needsRedraw = true;
    }
    if (devicesTriggered) {
      devicesTriggered = false;
      if (!ensureValidCurrentPath()) {
        reloadAll();
      }
      needsRedraw = true;
    }
    if (gitStatusDirty) {
      gitStatusDirty = false;
      needsRedraw = true;
    }

    // Proactively verify current directory and process cwd existence
    std::error_code cwdCheckEc;
    char cwdTestBuf[512];
    if ((!isTrashMode &&
         (!fs::exists(currentPath, cwdCheckEc) || !fs::is_directory(currentPath, cwdCheckEc))) ||
        (getcwd(cwdTestBuf, sizeof(cwdTestBuf)) == nullptr)) {
      if (ensureValidCurrentPath()) {
        needsRedraw = true;
      }
    }
    // Check for async size updates
    {
      std::lock_guard<std::mutex> lock(resultMutex);
      if (!resultQueue.empty()) {
        bool updated = false;
        bool hasNewResults = false;
        while (!resultQueue.empty()) {
          SizeResult res = resultQueue.front();
          resultQueue.pop_front();
          if (res.viewId == currentViewId) {
            hasNewResults = true;
            for (auto& f : currentFiles) {
              if (f.path == res.path) {
                f.size = res.size;
                updated = true;
                break;
              }
            }
          }
        }
        if (updated && sortMode == SortMode::SIZE) {
          fs::path prevPath;
          if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
            prevPath = currentFiles[selectedIndex].path;
          }
          sortList(currentFiles); // Re-sort if sorting by size
          if (!prevPath.empty()) {
            for (size_t i = 0; i < currentFiles.size(); ++i) {
              if (currentFiles[i].path == prevPath) {
                selectedIndex = i;
                break;
              }
            }
          }
        }
        if (updated || hasNewResults) {
          needsRedraw = true;
        }
      }
    }

    // Check for async search updates
    {
      std::lock_guard<std::mutex> lock(searchResultMutex);
      if (hasPendingSearchResults) {
        isSearching = true;

        // Remember previously selected path to restore cursor position
        fs::path prevSelectedPath;
        if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
          prevSelectedPath = currentFiles[selectedIndex].path;
        }

        currentFiles = pendingSearchResults;
        sortList(currentFiles);

        if (!prevSelectedPath.empty()) {
          bool found = false;
          for (size_t idx = 0; idx < currentFiles.size(); ++idx) {
            if (currentFiles[idx].path == prevSelectedPath) {
              selectedIndex = idx;
              found = true;
              break;
            }
          }
          if (!found) {
            if (selectedIndex >= currentFiles.size()) {
              selectedIndex = currentFiles.empty() ? 0 : currentFiles.size() - 1;
            }
          }
        } else {
          selectedIndex = 0;
          scrollOffset = 0;
        }

        setStatus(pendingSearchStatus);
        hasPendingSearchResults = false;
        needsRedraw = true;
      }
    }
    // Check for completed async tasks
    {
      std::lock_guard<std::mutex> lock(taskMutex);
      bool shouldReload = false;
      for (auto& task : activeTasks) {
        if (task->isFinished && !task->notified) {
          task->notified = true;
          setStatus(task->type + " task completed: " + task->statusMessage);
          shouldReload = true;
          needsRedraw = true;
        }
      }
      if (shouldReload) {
        reloadAll();
      }
    }

    if (needsRedraw) {
      if (!currentFiles.empty()) {
        if (selectedIndex >= currentFiles.size())
          selectedIndex = currentFiles.size() - 1;
      } else
        selectedIndex = 0;

      drawTabs();
      drawPinned();
      drawParent();
      drawCurrent();
      drawPreview();

      move(height - 1, 0);
      clrtoeol();

      attron(COLOR_PAIR(6) | A_BOLD);
      printw(width < 55 ? " Fz " : " Fyzenor ");
      attroff(COLOR_PAIR(6) | A_BOLD);

      if (isDiskUsageMode && width >= 44) {
        attron(COLOR_PAIR(3) | A_BOLD);
        printw(width < 65 ? " [DU] " : " [󰈐 DISK USAGE] ");
        attroff(COLOR_PAIR(3) | A_BOLD);
      }

      // Current git branch with ahead/behind counts (repo directories only)
      {
        std::string gitDir;
        auto gs = currentGitStatus(&gitDir);
        if (gs && gs->isRepo && gitDir == currentPath.string() && width >= 60) {
          std::string label = gs->branchLabel();
          if (!label.empty()) {
            std::string seg = " \xee\x82\xa0 " + label + " ";
            if (getcurx(stdscr) + (int)utf8_length(seg) < width - 12) {
              attron(COLOR_PAIR(15) | A_BOLD);
              printw("%s", seg.c_str());
              attroff(COLOR_PAIR(15) | A_BOLD);
            }
          }
        }
      }

      if (!multiSelection.empty() && width >= 40) {
        attron(COLOR_PAIR(9) | A_BOLD);
        printw(width < 60 ? " [%zu] " : " [%zu selected] ", multiSelection.size());
        attroff(COLOR_PAIR(9) | A_BOLD);
      }

      attron(A_DIM);
      std::string pathStr = isTrashMode ? "trash://" : currentPath.string();
      if (isArchiveMode)
        pathStr = archiveFile.filename().string() + "::/" + archivePrefix;
      int usedX = getcurx(stdscr);
      int maxPathW = std::max(6, width - usedX - 4);
      if ((int)utf8_length(pathStr) > maxPathW) {
        pathStr = utf8_safe_truncate_left(pathStr, std::max(1, maxPathW - 3));
      }
      printw(" %s", pathStr.c_str());
      attroff(A_DIM);

      if (!isTrashMode) {
        try {
          fs::space_info si = fs::space(currentPath);
          if (si.capacity > 0) {
            double pct = (double)(si.capacity - si.available) / si.capacity * 100.0;
            int filled = (int)(pct / 10.0 + 0.5);
            if (filled < 0)
              filled = 0;
            if (filled > 10)
              filled = 10;

            std::string bar = "";
            for (int j = 0; j < filled; ++j)
              bar += "█";
            for (int j = filled; j < 10; ++j)
              bar += "░";

            std::string rootName = getMountPoint(currentPath).filename().string();
            if (rootName.empty())
              rootName = "Root";

            std::string freeStr = formatSize(si.available);
            std::string capStr = formatSize(si.capacity);

            char diskBuf[128];
            std::snprintf(diskBuf, sizeof(diskBuf), " 󰋊 %s: [%s] %.0f%% (%s/%s free)",
                          rootName.c_str(), bar.c_str(), pct, freeStr.c_str(), capStr.c_str());

            int currentX = getcurx(stdscr);
            if (width - currentX > (int)std::string(diskBuf).length() + 35) {
              attron(COLOR_PAIR(6));
              printw("%s", diskBuf);
              attroff(COLOR_PAIR(6));
            }
          }
        } catch (...) {
        }
      }

      int rightOffset = 2; // Right padding

      int runningCount = 0;
      {
        std::lock_guard<std::mutex> lock(taskMutex);
        for (const auto& t : activeTasks) {
          if (!t->isFinished) {
            runningCount++;
          }
        }
      }
      if (runningCount > 0) {
        int visualLen = 12 + std::to_string(runningCount).length();
        attron(COLOR_PAIR(4) | A_BOLD);
        mvprintw(height - 1, width - visualLen - 2, "󰙵  Tasks • %d", runningCount);
        attroff(COLOR_PAIR(4) | A_BOLD);
        rightOffset += visualLen + 2;
      }

      if (!clipboard.paths.empty()) {
        int count = clipboard.paths.size();
        std::string clipStr;
        int colorPair = 0;
        if (clipboard.isCut) {
          clipStr = "󰆐  Cut • " + std::to_string(count);
          colorPair = 8; // Red/warning
        } else {
          clipStr = "󰆏  Yank • " + std::to_string(count);
          colorPair = 28; // Purple/Font
        }
        int visualLen = (clipboard.isCut ? 10 : 11) + std::to_string(count).length();
        attron(COLOR_PAIR(colorPair) | A_BOLD);
        mvprintw(height - 1, width - rightOffset - visualLen, "%s", clipStr.c_str());
        attroff(COLOR_PAIR(colorPair) | A_BOLD);
      }

      drawStatusToast();

      flushScreen();
      needsRedraw = false;
    }

    int ch = getch();
    if (!chooserFile.empty() && ch == 'C') {
      std::ofstream out(chooserFile);
      if (out.is_open()) {
        out << fs::absolute(currentPath).string() << "\n";
        out.close();
      }
      shouldExit = true;
      return;
    }
    std::string kName = keyToName(ch);
    if (!kName.empty() && pluginManager.handleKey(kName)) {
      needsRedraw = true;
      continue;
    }

    if (ch == 27) {
      nodelay(stdscr, TRUE);
      int ch1 = getch();
      int ch2 = getch();
      int ch3 = getch();
      int ch4 = getch();
      int ch5 = getch();
      nodelay(stdscr, FALSE);

      if (ch1 == '[' && ch2 == '2' && ch3 == '0' && ch4 == '0' && ch5 == '~') {
        std::string pastedData = "";
        while (true) {
          int c = getch();
          if (c == ERR) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            c = getch();
            if (c == ERR)
              break;
          }
          if (c == 27) {
            nodelay(stdscr, TRUE);
            int e1 = getch();
            int e2 = getch();
            int e3 = getch();
            int e4 = getch();
            int e5 = getch();
            nodelay(stdscr, FALSE);
            if (e1 == '[' && e2 == '2' && e3 == '0' && e4 == '1' && e5 == '~') {
              break;
            } else {
              pastedData += (char)c;
              if (e1 != ERR)
                pastedData += (char)e1;
              if (e2 != ERR)
                pastedData += (char)e2;
              if (e3 != ERR)
                pastedData += (char)e3;
              if (e4 != ERR)
                pastedData += (char)e4;
              if (e5 != ERR)
                pastedData += (char)e5;
            }
          } else {
            pastedData += (char)c;
          }
        }
        handlePastedData(pastedData);
        needsRedraw = true;
        continue;
      } else {
        if (ch1 == ERR) {
          clearSelection();
          clearDirectRender();
          requestedPath = "";
          {
            std::lock_guard<std::mutex> lock(previewMutex);
            cachedPath = "";
            cachedTextLines.clear();
            cachedBase64 = "";
          }
        }
        needsRedraw = true;
        continue;
      }
    }

    if (ch == KEY_MOUSE) {
      MEVENT event;
      if (getmouse(&event) == OK) {
#ifndef BUTTON4_PRESSED
#define BUTTON4_PRESSED 0x10000
#endif
#ifndef BUTTON4_CLICKED
#define BUTTON4_CLICKED 0x4000
#endif
#ifndef BUTTON5_PRESSED
#define BUTTON5_PRESSED 0x200000
#endif
#ifndef BUTTON5_CLICKED
#define BUTTON5_CLICKED 0x80000
#endif
        bool isScrollUp = (event.bstate & (BUTTON4_PRESSED | BUTTON4_CLICKED));
        bool isScrollDown = (event.bstate & (BUTTON5_PRESSED | BUTTON5_CLICKED));

        if (isScrollUp || isScrollDown) {
          auto pointInWindow = [](WINDOW* win, int px, int py) {
            if (!win)
              return false;
            int wy = 0, wx = 0, wh = 0, ww = 0;
            getbegyx(win, wy, wx);
            getmaxyx(win, wh, ww);
            return px >= wx && px < wx + ww && py >= wy && py < wy + wh;
          };
          auto stepIndex = [](size_t& idx, size_t count, bool up, size_t delta) {
            if (count == 0) {
              idx = 0;
              return;
            }
            if (up) {
              idx = (idx >= delta) ? (idx - delta) : 0;
            } else {
              idx = (idx + delta < count) ? (idx + delta) : (count - 1);
            }
          };
          auto scrollDualTabPane = [&](size_t paneTabIdx) {
            if (activeTabIndex == paneTabIdx) {
              stepIndex(selectedIndex, currentFiles.size(), isScrollUp, 1);
            } else if (paneTabIdx < tabs.size()) {
              stepIndex(tabs[paneTabIdx].selectedIndex, tabs[paneTabIdx].currentFiles.size(),
                        isScrollUp, 1);
            }
          };
          auto scrollCurrentPane = [&]() {
            size_t delta = (viewMode == ViewMode::VIEW_GRID) ? (size_t)getGridNumCols() : 1;
            stepIndex(selectedIndex, currentFiles.size(), isScrollUp, delta);
          };

          if (pointInWindow(winPreview, event.x, event.y)) {
            if (isDualPaneMode) {
              scrollDualTabPane(rightTabIndex);
            } else {
              int startLine = getPreviewContentStartLine();
              int limit = (winPreview ? getmaxy(winPreview) : height) - startLine - 2;
              int maxScroll = std::max(0, previewTotalLines - limit);

              if (isScrollUp) {
                previewScrollOffset = std::max(0, previewScrollOffset - 3);
              } else {
                previewScrollOffset = std::min(maxScroll, previewScrollOffset + 3);
              }
            }
            needsRedraw = true;
          } else if (pointInWindow(winPinned, event.x, event.y)) {
            stepIndex(pinnedIndex, pinnedPaths.size(), isScrollUp, 1);
            needsRedraw = true;
          } else if (pointInWindow(winCurrent, event.x, event.y)) {
            if (isDualPaneMode) {
              scrollDualTabPane(leftTabIndex);
            } else {
              scrollCurrentPane();
            }
            needsRedraw = true;
          } else {
            // Fallback scroll based on focus
            if (focusPinned) {
              stepIndex(pinnedIndex, pinnedPaths.size(), isScrollUp, 1);
            } else {
              scrollCurrentPane();
            }
            needsRedraw = true;
          }
        } else {
          bool isLeftClick = (event.bstate & (BUTTON1_CLICKED | BUTTON1_PRESSED));
          if (isLeftClick) {
            if (event.y == 0) {
              if (event.x >= width - 20) {
                toggleViewMode();
                continue;
              }
            } else if (winCurrent) {
              int cY = 0, cX = 0, cH = 0, cW = 0;
              getbegyx(winCurrent, cY, cX);
              getmaxyx(winCurrent, cH, cW);
              if (event.x >= cX && event.x < cX + cW && event.y >= cY && event.y < cY + cH) {
                if (viewMode == ViewMode::VIEW_GRID) {
                  int relY = event.y - cY - 1;
                  int relX = event.x - cX - 1;
                  GridLayout gl = computeGridLayout(cW, cH);

                  if (relX >= gl.startX && relX < gl.startX + gl.totalGridW &&
                      relY >= (gl.startY - 1) && relY < (gl.startY - 1 + gl.totalGridH)) {
                    int col = (relX - gl.startX) / (gl.cardW + gl.gapX);
                    int row = (relY - (gl.startY - 1)) / (gl.cardH + gl.gapY);
                    if (col >= 0 && col < gl.numCols && row >= 0 && row < gl.visibleRows) {
                      size_t clickedIdx = (gridScrollRow + row) * gl.numCols + col;
                      if (clickedIdx < currentFiles.size()) {
                        focusPinned = false;
                        if (clickedIdx == selectedIndex) {
                          openFile();
                          if (shouldExit)
                            return;
                        } else {
                          selectedIndex = clickedIdx;
                        }
                        needsRedraw = true;
                      }
                    }
                  } else if (gl.showInspector && relY >= (gl.usableH - gl.inspH)) {
                    if (event.x >= cX + cW - 18) {
                      toggleViewMode();
                      continue;
                    }
                  }
                }
              }
            }
          }
        }
      }
      continue;
    }
    if (ch == ERR) {
      bool statusTimedOut = false;
      {
        std::lock_guard<std::mutex> lock(statusMutex);
        if (!statusMessage.empty()) {
          auto now = std::chrono::steady_clock::now();
          if (std::chrono::duration_cast<std::chrono::milliseconds>(now - statusTime).count() >
              1800) {
            statusMessage = "";
            statusTimedOut = true;
          }
        }
      }
      if (imageReady || searchReady || gridThumbnailReady || statusTimedOut) {
        needsRedraw = true;
        imageReady = false;
        searchReady = false;
        gridThumbnailReady = false;
      }
      continue;
    }
    bool clearedStatus = false;
    if (ch != ERR) {
      std::lock_guard<std::mutex> lock(statusMutex);
      if (!statusMessage.empty()) {
        statusMessage.clear();
        clearedStatus = true;
      }
    }
    needsRedraw = true;

    // Check for custom key bindings macro first!
    if (!focusPinned && ch != ERR) {
      auto macroIt = customMacros.find(ch);
      if (macroIt != customMacros.end()) {
        executeMacro(macroIt->second);
        continue;
      }
    }

    if (ch == 'q' || ch == 'Q') {
      bool active = false;
      {
        std::lock_guard<std::mutex> lock(taskMutex);
        for (const auto& t : activeTasks) {
          if (!t->isFinished) {
            active = true;
            break;
          }
        }
      }
      if (active) {
        std::string confirm = promptInput("Quit with active tasks in progress? (y/n)");
        if (confirm != "y" && confirm != "Y") {
          needsRedraw = true;
          continue;
        }
      }
      if (ch == 'Q') {
        cwdFile.clear();
      }
      return;
    }
    if (ch == KEY_RESIZE) {
      clearDirectRender();
      {
        std::lock_guard<std::mutex> lock(previewMutex);
        sessionImageCache.clear();
        sessionImageCacheKeys.clear();
        cachedPath = "";
      }
      updateLayout();
      needsRedraw = true;
      continue;
    }
    if (ch == 18 || ch == KEY_F(5)) { // Ctrl+R or F5
      handleRefresh();
      continue;
    }
    if (ch == 5) { // Ctrl+E -> Scroll preview pane down
      if (!isDualPaneMode && !hidePreview) {
        int limit =
            (winPreview ? getmaxy(winPreview) : height) - getPreviewContentStartLine() - 2;
        int maxScroll = std::max(0, previewTotalLines - limit);
        if (previewScrollOffset < maxScroll) {
          previewScrollOffset = std::min(maxScroll, previewScrollOffset + 3);
          needsRedraw = true;
        }
      }
      continue;
    }
    if (ch == 25) { // Ctrl+Y -> Scroll preview pane up
      if (!isDualPaneMode && !hidePreview) {
        if (previewScrollOffset > 0) {
          previewScrollOffset = std::max(0, previewScrollOffset - 3);
          needsRedraw = true;
        }
      }
      continue;
    }
    if (ch == KEY_F(2)) {
      toggleDualPaneMode();
      continue;
    }
    if (ch == KEY_F(3)) { // F3 (Toggle Preview Pane visibility)
      if (!isDualPaneMode) {
        clearDirectRender();
        if (viewMode == ViewMode::VIEW_GRID) {
          viewMode = ViewMode::VIEW_COLUMNS;
          hidePreview = false;
          setStatus("Switched to Miller Columns View");
        } else {
          hidePreview = !hidePreview;
          setStatus(hidePreview ? "Preview hidden" : "Preview visible");
        }
        updateLayout();
        reloadAll();
        needsRedraw = true;
      }
      continue;
    }
    if (ch == KEY_F(4)) { // F4 (Toggle Parent Pane visibility)
      if (!isDualPaneMode) {
        hideParent = !hideParent;
        updateLayout();
        reloadAll();
        setStatus(hideParent ? "Parent pane hidden" : "Parent pane visible");
        needsRedraw = true;
      }
      continue;
    }
    if (ch == KEY_F(7)) { // F7 (Full-screen scrollable preview)
      drawFullScreenPreview();
      continue;
    }
    if (ch == KEY_F(6)) { // F6 (Toggle Pinned Pane visibility)
      if (!isDualPaneMode) {
        hidePinned = !hidePinned;
        if (hidePinned) {
          focusPinned = false;
        }
        updateLayout();
        reloadAll();
        setStatus(hidePinned ? "Pinned pane hidden" : "Pinned pane visible");
        needsRedraw = true;
      }
      continue;
    }
    if (ch == 7) { // Ctrl+G (Grow focused pane width or launch lazygit)
      if (isDualPaneMode) {
        if (focusLeftPane) {
          dualPaneSplitOffset++;
        } else {
          dualPaneSplitOffset--;
        }
        updateLayout();
        reloadAll();
        setStatus("Split adjusted (left: " + std::to_string(width / 2 + dualPaneSplitOffset) +
                  " cols, right: " + std::to_string(width - (width / 2 + dualPaneSplitOffset)) +
                  " cols)");
        needsRedraw = true;
      } else {
        if (isCommandAvailable("lazygit")) {
          const char* tmuxEnv = std::getenv("TMUX");
          if (tmuxEnv && isCommandAvailable("tmux")) {
            std::string runCmd = "tmux display-popup -d " + escapeShellArg(currentPath.string()) +
                                 " -w 85% -h 85% -EE lazygit";
            int res = std::system(runCmd.c_str());
            (void)res;
            reloadAll();
          } else {
            suspendTerminal();
            std::string runCmd = "cd " + escapeShellArg(currentPath.string()) + " && lazygit";
            int res = std::system(runCmd.c_str());
            (void)res;
            resumeTerminal();
            reloadAll();
          }
        } else {
          setStatus("Error: lazygit is not installed or not found in PATH");
        }
      }
      continue;
    }
    if (ch == 2 || ch == 8) { // Ctrl+B or Ctrl+H (Shrink focused pane width)
      if (isDualPaneMode) {
        if (focusLeftPane) {
          dualPaneSplitOffset--;
        } else {
          dualPaneSplitOffset++;
        }
        updateLayout();
        reloadAll();
        setStatus("Split adjusted (left: " + std::to_string(width / 2 + dualPaneSplitOffset) +
                  " cols, right: " + std::to_string(width - (width / 2 + dualPaneSplitOffset)) +
                  " cols)");
        needsRedraw = true;
      }
      continue;
    }
    if (ch == '\t') {
      if (!chooserFile.empty()) {
        toggleSelection(true);
        continue;
      }
      if (isDualPaneMode) {
        size_t nextTab = (activeTabIndex == leftTabIndex) ? rightTabIndex : leftTabIndex;
        switchTab(nextTab);
        focusLeftPane = (activeTabIndex == leftTabIndex);
      } else if (!hidePinned) {
        focusPinned = !focusPinned;
        if (width < 95) {
          clearDirectRender();
          updateLayout();
        }
      } else {
        toggleSelection(true);
      }
      continue;
    }
    if (ch == KEY_BTAB) {
      if (!chooserFile.empty()) {
        toggleSelection(false);
        if (selectedIndex > 0) {
          selectedIndex--;
          if (activeTabIndex < tabs.size()) {
            tabs[activeTabIndex].selectedIndex = selectedIndex;
          }
        }
        continue;
      }
    }

    if (ch == 't') {
      createTab();
      continue;
    }
    if (ch == 'W' || ch == 23) {
      closeTab();
      continue;
    }
    if (ch == '[') {
      size_t targetIdx = (activeTabIndex > 0) ? (activeTabIndex - 1) : (tabs.size() - 1);
      if (targetIdx != activeTabIndex) {
        switchTab(targetIdx);
      } else {
        needsRedraw = clearedStatus;
      }
      continue;
    }
    if (ch == ']') {
      size_t targetIdx = (activeTabIndex < tabs.size() - 1) ? (activeTabIndex + 1) : 0;
      if (targetIdx != activeTabIndex) {
        switchTab(targetIdx);
      } else {
        needsRedraw = clearedStatus;
      }
      continue;
    }
    if (ch >= '0' && ch <= '9') {
      size_t targetIdx = (ch == '0') ? 9 : (ch - '1');
      if (targetIdx < tabs.size() && targetIdx != activeTabIndex) {
        switchTab(targetIdx);
      } else {
        needsRedraw = clearedStatus;
      }
      continue;
    }
    if (ch == 15) { // Ctrl+O
      handleGoBack();
      continue;
    }
    if (ch == 16) { // Ctrl+P
      handleGoForward();
      continue;
    }
    if (ch == 'H') {
      drawHistoryOverlay();
      continue;
    }

    if (focusPinned) {
      switch (ch) {
      case 'j':
      case KEY_DOWN:
        if (!pinnedPaths.empty()) {
          if (pinnedIndex < pinnedPaths.size() - 1)
            pinnedIndex++;
          else
            pinnedIndex = 0;
        }
        break;
      case 'k':
      case KEY_UP:
        if (!pinnedPaths.empty()) {
          if (pinnedIndex > 0)
            pinnedIndex--;
          else
            pinnedIndex = pinnedPaths.size() - 1;
        }
        break;
      case 10:
        jumpToPin();
        break;
      case 'd':
        handleUnpin();
        break;
      case 'V':
        toggleViewMode();
        break;
      }
    } else {
      switch (ch) {
      case 'j':
      case KEY_DOWN:
        if (viewMode == ViewMode::VIEW_GRID) {
          int numCols = getGridNumCols();
          size_t N = currentFiles.size();
          if (N > 0 && numCols > 0) {
            size_t curRow = selectedIndex / numCols;
            size_t totalRows = (N + numCols - 1) / numCols;
            if (curRow + 1 < totalRows) {
              size_t nextIdx = (curRow + 1) * numCols + (selectedIndex % numCols);
              if (nextIdx >= N)
                nextIdx = N - 1;
              selectedIndex = nextIdx;
            } else {
              size_t col = selectedIndex % numCols;
              selectedIndex = (col < N) ? col : 0;
            }
          }
        } else {
          if (!currentFiles.empty()) {
            if (selectedIndex < currentFiles.size() - 1)
              selectedIndex++;
            else
              selectedIndex = 0;
          }
        }
        break;
      case 'k':
      case KEY_UP:
        if (viewMode == ViewMode::VIEW_GRID) {
          int numCols = getGridNumCols();
          size_t N = currentFiles.size();
          if (N > 0 && numCols > 0) {
            size_t curRow = selectedIndex / numCols;
            size_t totalRows = (N + numCols - 1) / numCols;
            if (curRow > 0) {
              selectedIndex = (curRow - 1) * numCols + (selectedIndex % numCols);
            } else {
              size_t col = selectedIndex % numCols;
              size_t target = (totalRows - 1) * numCols + col;
              if (target >= N)
                target = N - 1;
              selectedIndex = target;
            }
          }
        } else {
          if (!currentFiles.empty()) {
            if (selectedIndex > 0)
              selectedIndex--;
            else
              selectedIndex = currentFiles.size() - 1;
          }
        }
        break;
      case 'l':
      case KEY_RIGHT:
        if (viewMode == ViewMode::VIEW_GRID) {
          if (!currentFiles.empty()) {
            if (selectedIndex + 1 < currentFiles.size())
              selectedIndex++;
            else
              selectedIndex = 0;
          }
        } else {
          openFile();
          if (shouldExit)
            return;
        }
        break;
      case 10:
      case 13:
      case KEY_ENTER:
        openFile();
        if (shouldExit)
          return;
        break;
      case 'h':
      case KEY_LEFT:
        if (viewMode == ViewMode::VIEW_GRID) {
          if (!currentFiles.empty()) {
            if (selectedIndex > 0)
              selectedIndex--;
            else
              selectedIndex = currentFiles.size() - 1;
          }
        } else {
          goUp();
        }
        break;
      case 127:
      case KEY_BACKSPACE:
        goUp();
        break;
      case KEY_NPAGE:
        if (!currentFiles.empty()) {
          if (viewMode == ViewMode::VIEW_GRID) {
            int numCols = getGridNumCols();
            if (selectedIndex + numCols * 3 < currentFiles.size())
              selectedIndex += numCols * 3;
            else
              selectedIndex = currentFiles.size() - 1;
          } else {
            int step = std::max(5, height - 6);
            if (selectedIndex + step < currentFiles.size())
              selectedIndex += step;
            else
              selectedIndex = currentFiles.size() - 1;
          }
        }
        break;
      case KEY_PPAGE:
        if (!currentFiles.empty()) {
          if (viewMode == ViewMode::VIEW_GRID) {
            int numCols = getGridNumCols();
            if (selectedIndex >= (size_t)(numCols * 3))
              selectedIndex -= numCols * 3;
            else
              selectedIndex = 0;
          } else {
            int step = std::max(5, height - 6);
            if (selectedIndex >= (size_t)step)
              selectedIndex -= step;
            else
              selectedIndex = 0;
          }
        }
        break;
      case 'g':
      case KEY_HOME:
        selectedIndex = 0;
        scrollOffset = 0;
        gridScrollRow = 0;
        break;
      case 'G':
      case KEY_END:
        if (!currentFiles.empty()) {
          selectedIndex = currentFiles.size() - 1;
          if (viewMode != ViewMode::VIEW_GRID) {
            int visibleHeight = height - 5;
            if (visibleHeight > 0) {
              if (selectedIndex > (size_t)visibleHeight) {
                scrollOffset = selectedIndex - visibleHeight;
              } else {
                scrollOffset = 0;
              }
            } else {
              scrollOffset = 0;
            }
          }
        }
        break;
      case 'V':
        toggleViewMode();
        break;
      case 'P':
        handlePin();
        break;
      case 'U':
        toggleDiskUsageMode();
        break;
      case ' ':
      case 9: // Tab
        toggleSelection(true);
        break;
      case KEY_BTAB: // Shift-Tab
      case 'v':
        toggleSelection(false);
        break;
      case 'a':
        selectAll();
        break;
      case 4: // Ctrl-D (Drag Out)
        handleDragOut();
        break;
      case 27:
        clearSelection();
        break;
      case 'y':
        handleCopy();
        break;
      case 'Y':
        handlePasteSymlink();
        break;
      case 'd':
      case KEY_DC:
        if (isTrashMode) {
          handleDelete();
        } else {
          handleMoveToTrash();
        }
        break;
      case 'D':
        handleDelete();
        break;
      case 'T':
        toggleTrashMode();
        break;
      case 'x':
        handleCut();
        break;
      case 'u':
        if (!isTrashMode) {
          handleUndo();
        }
        break;
      case 'R': // Redo (U is already used for disk usage)
        if (!isTrashMode) {
          handleRedo();
        }
        break;
      case 'p':
        handlePaste();
        break;
      case 'r':
        if (isTrashMode) {
          handleRestoreFromTrash();
        } else {
          handleRename();
        }
        break;
      case 'E':
        if (isArchiveMode) {
          handleArchiveExtract(true);
        }
        break;
      case 'e':
        if (isTrashMode) {
          handleEmptyTrash();
        } else {
          handleExtract();
        }
        break;
      case 'm':
        drawDevicesOverlay();
        break;
      case 'O':
        drawOpenWithOverlay();
        break;
      case 'n':
        handleCreate();
        break;
      case 'z':
        handleZip();
        break;
      case 'Z': // Frecency jump (same key as Yazi's zoxide integration)
        if (!isTrashMode) {
          drawFrecencyOverlay();
        }
        break;
      case '.':
        toggleHidden();
        break;
      case 'c':
        handleCopyPath();
        break;
      case 'C':
        if (!chooserFile.empty()) {
          std::ofstream out(chooserFile);
          if (out.is_open()) {
            out << fs::absolute(currentPath).string() << "\n";
            out.close();
          }
          shouldExit = true;
          return;
        }
        break;
      case 's':
        toggleSort();
        break;
      case ':':
        handleShellCommand();
        break;
      case '/':
        handleSearch();
        break;
      case 'i':
        showFileDetails();
        break;
      case 'I':
        drawPermissionsOverlay();
        break;
      case 'f':
        handleFuzzyFind();
        break;
      case 'F':
        drawFullScreenPreview();
        break;
      case 'w':
        drawTasksOverlay();
        break;
      case '?':
        drawHelpOverlay();
        break;
      }
    }
  }
}

