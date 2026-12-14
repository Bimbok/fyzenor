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

void FileManager::drawHistoryOverlay() {
  clearDirectRender();
  if (activeTabIndex >= tabs.size())
    return;
  auto& tab = tabs[activeTabIndex];

  std::vector<fs::path> hist = tab.backHistory;
  std::reverse(hist.begin(), hist.end());

  int h = 15;
  int w = 70;
  if (h > height - 4)
    h = height - 4;
  if (w > width - 4)
    w = width - 4;
  if (h < 6)
    h = 6;
  if (w < 20)
    w = 20;

  int startY = (height - h) / 2;
  int startX = (width - w) / 2;

  WINDOW* histWin = newwin(h, w, startY, startX);
  if (!histWin)
    return;
  keypad(histWin, TRUE);
  wtimeout(histWin, 200);

  size_t selectedHistoryIndex = 0;

  while (true) {
    werase(histWin);
    wattron(histWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(histWin);
    wattroff(histWin, COLOR_PAIR(6) | A_BOLD);

    wattron(histWin, COLOR_PAIR(1) | A_BOLD);
    std::string title = " Navigation History";
    mvwprintw(histWin, 1, 2, "%s", title.c_str());
    wattroff(histWin, COLOR_PAIR(1) | A_BOLD);

    if (hist.empty()) {
      wattron(histWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(histWin, h / 2, (w - 20) / 2, "No history recorded yet");
      wattroff(histWin, A_ITALIC | COLOR_PAIR(27));
    } else {
      int maxLines = h - 4;
      for (int i = 0; i < maxLines && i < (int)hist.size(); ++i) {
        const auto& path = hist[i];
        bool isSel = (i == (int)selectedHistoryIndex);
        int lineY = 3 + i;

        std::string pathStr = path.string();
        if ((int)pathStr.length() > w - 6) {
          pathStr = utf8_safe_truncate_left(pathStr, w - 6);
        }

        if (isSel) {
          wattron(histWin, COLOR_PAIR(6) | A_BOLD);
          for (int j = 1; j < w - 1; ++j) {
            mvwaddch(histWin, lineY, j, ' ');
          }
          mvwprintw(histWin, lineY, 2, "➜ %s", pathStr.c_str());
          wattroff(histWin, COLOR_PAIR(6) | A_BOLD);
        } else {
          mvwprintw(histWin, lineY, 2, "  %s", pathStr.c_str());
        }
      }
    }

    wattron(histWin, A_DIM);
    mvwprintw(histWin, h - 2, 2, "[Enter] Jump  [Esc/q] Close");
    wattroff(histWin, A_DIM);

    wrefresh(histWin);

    int ch = wgetch(histWin);
    if (ch == ERR)
      continue;
    if (ch == 'q' || ch == 27) {
      break;
    }
    if (ch == 'j' || ch == KEY_DOWN) {
      if (!hist.empty() && selectedHistoryIndex < hist.size() - 1) {
        selectedHistoryIndex++;
      }
    }
    if (ch == 'k' || ch == KEY_UP) {
      if (selectedHistoryIndex > 0) {
        selectedHistoryIndex--;
      }
    }
    if (ch == 10) {
      if (!hist.empty() && selectedHistoryIndex < hist.size()) {
        fs::path target = hist[selectedHistoryIndex];
        changeDirectory(target, true);
        reloadAll();
        selectedIndex = 0;
        scrollOffset = 0;
        setStatus("Jumped to history entry");
        break;
      }
    }
  }

  delwin(histWin);
  updateLayout();
}

void FileManager::drawFrecencyOverlay() {
  clearDirectRender();
  if (!configFrecency) {
    setStatus("Frecency jump is disabled (set frecency = true in config.toml)");
    return;
  }

  // Fetch once; filtering happens locally so no subprocess runs per keystroke.
  std::vector<FrecencyEntry> all = frecencyStore.ranked();
  const std::string currentKey = currentPath.lexically_normal().string();
  all.erase(std::remove_if(all.begin(), all.end(), [&](const FrecencyEntry& e) {
              return fs::path(e.path).lexically_normal().string() == currentKey;
            }),
            all.end());

  int h = 18;
  int w = 76;
  if (h > height - 4)
    h = height - 4;
  if (w > width - 4)
    w = width - 4;
  if (h < 8)
    h = 8;
  if (w < 30)
    w = 30;

  int startY = (height - h) / 2;
  int startX = (width - w) / 2;

  WINDOW* jumpWin = newwin(h, w, startY, startX);
  if (!jumpWin)
    return;
  keypad(jumpWin, TRUE);
  wtimeout(jumpWin, 200);

  const char* homeEnv = std::getenv("HOME");
  const std::string homeDir = homeEnv ? homeEnv : "";
  auto displayPath = [&](const std::string& p) {
    if (!homeDir.empty() && p.rfind(homeDir + "/", 0) == 0)
      return "~" + p.substr(homeDir.size());
    return p;
  };

  std::string query;
  std::vector<FrecencyEntry> filtered;
  std::vector<std::string> terms;
  size_t selected = 0;
  size_t scroll = 0;
  bool refilter = true;

  while (true) {
    if (refilter) {
      terms = FrecencyStore::splitTerms(query);
      filtered.clear();
      for (const auto& entry : all) {
        if (FrecencyStore::matches(entry.path, terms))
          filtered.push_back(entry);
      }
      selected = 0;
      scroll = 0;
      refilter = false;
    }

    const int listRows = std::max(1, h - 6);
    if (selected >= filtered.size() && !filtered.empty())
      selected = filtered.size() - 1;
    if (selected < scroll)
      scroll = selected;
    if (selected >= scroll + (size_t)listRows)
      scroll = selected - listRows + 1;

    werase(jumpWin);
    wattron(jumpWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(jumpWin);
    wattroff(jumpWin, COLOR_PAIR(6) | A_BOLD);

    wattron(jumpWin, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(jumpWin, 1, 2, " Frecency Jump [%s]",
              frecencyStore.usingZoxide() ? "zoxide" : "local");
    wattroff(jumpWin, COLOR_PAIR(1) | A_BOLD);

    mvwprintw(jumpWin, 2, 2, "> %s", query.c_str());
    wattron(jumpWin, A_DIM);
    mvwprintw(jumpWin, 2, w - 14, "%zu dirs", filtered.size());
    wattroff(jumpWin, A_DIM);

    if (all.empty()) {
      wattron(jumpWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(jumpWin, h / 2, 3, "No directory history yet - browse around first");
      wattroff(jumpWin, A_ITALIC | COLOR_PAIR(27));
    } else if (filtered.empty()) {
      wattron(jumpWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(jumpWin, h / 2, 3, "No matching directories");
      wattroff(jumpWin, A_ITALIC | COLOR_PAIR(27));
    } else {
      for (int row = 0; row < listRows; ++row) {
        size_t idx = scroll + row;
        if (idx >= filtered.size())
          break;
        int lineY = 4 + row;
        bool isSel = (idx == selected);
        const auto& entry = filtered[idx];

        char scoreBuf[16];
        std::snprintf(scoreBuf, sizeof(scoreBuf), "%6.1f", entry.score);
        std::string pathStr = displayPath(entry.path);
        int maxPathW = w - 14;
        if ((int)utf8_length(pathStr) > maxPathW)
          pathStr = utf8_safe_truncate_left(pathStr, maxPathW);

        if (isSel) {
          wattron(jumpWin, COLOR_PAIR(6) | A_BOLD);
          for (int j = 1; j < w - 1; ++j)
            mvwaddch(jumpWin, lineY, j, ' ');
        }
        mvwprintw(jumpWin, lineY, 2, "%s  %s", scoreBuf, pathStr.c_str());
        if (isSel)
          wattroff(jumpWin, COLOR_PAIR(6) | A_BOLD);
      }
    }

    wattron(jumpWin, A_DIM);
    mvwprintw(jumpWin, h - 2, 2, "[Enter] Jump  [Esc] Close  [Up/Down] Select");
    wattroff(jumpWin, A_DIM);
    wrefresh(jumpWin);

    int ch = wgetch(jumpWin);
    if (ch == ERR)
      continue;
    if (ch == 27)
      break;
    if (ch == KEY_UP || ch == 16) { // Up / Ctrl+P
      if (selected > 0)
        selected--;
      continue;
    }
    if (ch == KEY_DOWN || ch == 14) { // Down / Ctrl+N
      if (selected + 1 < filtered.size())
        selected++;
      continue;
    }
    if (ch == 10 || ch == KEY_ENTER) {
      if (!filtered.empty() && selected < filtered.size()) {
        fs::path target = filtered[selected].path;
        std::error_code ec;
        if (fs::is_directory(target, ec)) {
          changeDirectory(target, true);
          setStatus("Jumped to " + displayPath(target.string()));
        } else {
          setStatus("Directory no longer exists: " + displayPath(target.string()));
        }
        break;
      }
      continue;
    }
    if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
      if (!query.empty()) {
        // Remove one whole UTF-8 codepoint.
        while (!query.empty() && (static_cast<unsigned char>(query.back()) & 0xC0) == 0x80)
          query.pop_back();
        if (!query.empty())
          query.pop_back();
        refilter = true;
      }
      continue;
    }
    if (ch >= 32 && ch < 257 && ch != 127) { // printable input, incl. UTF-8 bytes
      query += static_cast<char>(ch);
      refilter = true;
    }
  }

  delwin(jumpWin);
  updateLayout();
}

void FileManager::drawOpenWithOverlay() {
  clearDirectRender();
  if (isArchiveMode) {
    setStatus("Open With is unavailable for virtual archive members; extract them first");
    return;
  }

  std::vector<fs::path> paths;
  for (const auto& path : getTargetPaths()) {
    std::error_code ec;
    if (!fs::is_directory(path, ec))
      paths.push_back(path);
  }
  if (paths.empty()) {
    setStatus("Open With: select a file (directories are opened normally)");
    return;
  }

  const std::string mimeType = detectOpenWithMimeType(paths.front());
  if (mimeType.empty()) {
    setStatus("Open With: could not detect file type (install xdg-utils or file)");
    return;
  }
  for (size_t i = 1; i < paths.size(); ++i) {
    if (detectOpenWithMimeType(paths[i]) != mimeType) {
      setStatus("Open With: multi-selection must contain one file type");
      return;
    }
  }

  auto applications = discoverOpenWithApplications(mimeType, openWithEnvironmentFromProcess());
  const std::string targetName = paths.front().filename().string();

  int h = std::min(19, std::max(9, height - 4));
  int w = std::min(78, std::max(32, width - 4));
  const int startY = std::max(0, (height - h) / 2);
  const int startX = std::max(0, (width - w) / 2);
  WINDOW* openWin = newwin(h, w, startY, startX);
  if (!openWin)
    return;
  keypad(openWin, TRUE);
  wtimeout(openWin, -1);

  size_t selected = 0;
  size_t scroll = 0;
  bool accepted = false;
  bool makeDefault = false;
  bool useSystemDefault = false;

  while (true) {
    const int listRows = std::max(1, h - 7);
    if (!applications.empty()) {
      selected = std::min(selected, applications.size() - 1);
      if (selected < scroll)
        scroll = selected;
      if (selected >= scroll + static_cast<size_t>(listRows))
        scroll = selected - listRows + 1;
    }

    werase(openWin);
    wattron(openWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(openWin);
    wattroff(openWin, COLOR_PAIR(6) | A_BOLD);
    wattron(openWin, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(openWin, 1, 2, " Open With");
    wattroff(openWin, COLOR_PAIR(1) | A_BOLD);

    std::string subtitle = targetName;
    if (paths.size() > 1)
      subtitle += " (+" + std::to_string(paths.size() - 1) + " more)";
    subtitle += "  -  " + mimeType;
    subtitle = utf8_safe_truncate(subtitle, std::max(4, w - 6));
    wattron(openWin, A_DIM);
    mvwprintw(openWin, 2, 2, "%s", subtitle.c_str());
    wattroff(openWin, A_DIM);

    if (applications.empty()) {
      wattron(openWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(openWin, 4, 3, "%s", utf8_safe_truncate(
                                        "No compatible desktop applications found", w - 6)
                                        .c_str());
      wattroff(openWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(openWin, 6, 3, "%s",
                utf8_safe_truncate("Enter opens with the system default", w - 6).c_str());
    } else {
      for (int row = 0; row < listRows; ++row) {
        const size_t index = scroll + row;
        if (index >= applications.size())
          break;
        const auto& app = applications[index];
        const int lineY = 4 + row;
        const bool isSelected = index == selected;
        if (isSelected) {
          wattron(openWin, COLOR_PAIR(6) | A_BOLD);
          for (int x = 1; x < w - 1; ++x)
            mvwaddch(openWin, lineY, x, ' ');
        }

        std::string marker = app.isDefault ? " [default]" : (app.terminal ? " [terminal]" : "");
        std::string details = app.genericName.empty() ? app.id : app.genericName;
        const int detailsWidth = std::min<int>(26, std::max(0, w / 3));
        details = utf8_safe_truncate(details, detailsWidth);
        const int nameWidth = std::max(4, w - 10 - detailsWidth);
        std::string name = utf8_safe_truncate(app.name + marker, nameWidth);
        mvwprintw(openWin, lineY, 2, "%s %s", isSelected ? ">" : " ", name.c_str());
        if (detailsWidth > 4 && w > 48) {
          wattron(openWin, A_DIM);
          mvwprintw(openWin, lineY, w - 2 - detailsWidth, "%s", details.c_str());
          wattroff(openWin, A_DIM);
        }
        if (isSelected)
          wattroff(openWin, COLOR_PAIR(6) | A_BOLD);
      }

      if (applications.size() > static_cast<size_t>(listRows)) {
        wattron(openWin, A_DIM);
        mvwprintw(openWin, h - 3, 2, "%zu/%zu", selected + 1, applications.size());
        wattroff(openWin, A_DIM);
      }
    }

    wattron(openWin, A_DIM);
    const std::string footer = applications.empty()
                                   ? "[Enter] System default  [Esc/q] Close"
                                   : "[Enter] Open  [d] Set default + open  [Esc] Close";
    mvwprintw(openWin, h - 2, 2, "%s", utf8_safe_truncate(footer, w - 4).c_str());
    wattroff(openWin, A_DIM);
    wrefresh(openWin);

    const int ch = wgetch(openWin);
    if (ch == 27 || ch == 'q')
      break;
    if (ch == KEY_UP || ch == 'k' || ch == 16) {
      if (selected > 0)
        --selected;
      continue;
    }
    if (ch == KEY_DOWN || ch == 'j' || ch == 14) {
      if (selected + 1 < applications.size())
        ++selected;
      continue;
    }
    if (ch == KEY_HOME || ch == 'g') {
      selected = 0;
      continue;
    }
    if (ch == KEY_END || ch == 'G') {
      if (!applications.empty())
        selected = applications.size() - 1;
      continue;
    }
    if (ch == KEY_NPAGE) {
      if (!applications.empty())
        selected = std::min(applications.size() - 1, selected + static_cast<size_t>(listRows));
      continue;
    }
    if (ch == KEY_PPAGE) {
      selected = selected > static_cast<size_t>(listRows) ? selected - listRows : 0;
      continue;
    }
    if (ch == 'd' && applications.empty())
      continue;
    if (ch == 10 || ch == 13 || ch == KEY_ENTER || ch == 'd') {
      accepted = true;
      makeDefault = ch == 'd' && !applications.empty();
      useSystemDefault = applications.empty();
      break;
    }
  }
  delwin(openWin);

  if (accepted && !useSystemDefault && selected < applications.size()) {
    const auto application = applications[selected];
    std::string defaultError;
    if (makeDefault)
      setOpenWithDefault(mimeType, application.id, &defaultError);

    const auto commands = buildOpenWithCommands(application, paths);
    if (commands.empty()) {
      setStatus("Open With: invalid Exec command in " + application.id);
      updateLayout();
      return;
    }

    int launchStatus = 0;
    if (application.terminal) {
      suspendTerminal();
      for (const auto& command : commands) {
        launchStatus = decodeSystemExitStatus(system(command.c_str()));
        if (launchStatus != 0)
          break;
      }
      resumeTerminal();
    } else {
      for (const auto& command : commands) {
        const std::string detached = "( " + command + " ) >/dev/null 2>&1 </dev/null &";
        launchStatus = decodeSystemExitStatus(system(detached.c_str()));
        if (launchStatus != 0)
          break;
      }
    }
    updateLayout();
    if (!defaultError.empty()) {
      setStatus("Launched " + application.name + "; default not saved: " + defaultError);
    } else if (launchStatus != 0) {
      setStatus(application.name + " exited with code " + std::to_string(launchStatus));
    } else {
      setStatus("Launched " + application.name +
                (makeDefault ? " (saved as default for " + mimeType + ")" : ""));
    }
    return;
  }

  if (accepted && useSystemDefault) {
    int launchStatus = 0;
    for (const auto& path : paths) {
#ifdef __APPLE__
      const std::string command = "open " + escapeShellArg(path.string());
#else
      const std::string command = "xdg-open " + escapeShellArg(path.string());
#endif
      launchStatus = decodeSystemExitStatus(system((command + " >/dev/null 2>&1 </dev/null &").c_str()));
      if (launchStatus != 0)
        break;
    }
    setStatus(launchStatus == 0 ? "Launched system default for " + targetName
                                : "System opener failed with code " + std::to_string(launchStatus));
  }
  updateLayout();
}

void FileManager::drawPermissionsOverlay() {
  clearDirectRender();
  if (currentFiles.empty() || selectedIndex >= currentFiles.size())
    return;
  fs::path filePath = currentFiles[selectedIndex].path;

  fs::perms perms;
  try {
    perms = fs::status(filePath).permissions();
  } catch (...) {
    setStatus("Error: Cannot read file permissions");
    return;
  }

  bool grid[3][3];
  grid[0][0] = (perms & fs::perms::owner_read) != fs::perms::none;
  grid[0][1] = (perms & fs::perms::owner_write) != fs::perms::none;
  grid[0][2] = (perms & fs::perms::owner_exec) != fs::perms::none;

  grid[1][0] = (perms & fs::perms::group_read) != fs::perms::none;
  grid[1][1] = (perms & fs::perms::group_write) != fs::perms::none;
  grid[1][2] = (perms & fs::perms::group_exec) != fs::perms::none;

  grid[2][0] = (perms & fs::perms::others_read) != fs::perms::none;
  grid[2][1] = (perms & fs::perms::others_write) != fs::perms::none;
  grid[2][2] = (perms & fs::perms::others_exec) != fs::perms::none;

  std::string owner = "";
  std::string group = "";
  struct stat info;
  if (stat(filePath.c_str(), &info) == 0) {
    struct passwd* pw = getpwuid(info.st_uid);
    struct group* gr = getgrgid(info.st_gid);
    owner = pw ? pw->pw_name : std::to_string(info.st_uid);
    group = gr ? gr->gr_name : std::to_string(info.st_gid);
  }

  int h = 18;
  int w = 60;
  if (h > height - 4)
    h = height - 4;
  if (w > width - 4)
    w = width - 4;
  if (h < 6)
    h = 6;
  if (w < 20)
    w = 20;

  int startY = (height - h) / 2;
  int startX = (width - w) / 2;

  WINDOW* permWin = newwin(h, w, startY, startX);
  if (!permWin)
    return;
  keypad(permWin, TRUE);
  wtimeout(permWin, 200);

  int activeRow = 0;
  int activeCol = 0;

  while (true) {
    werase(permWin);
    wattron(permWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(permWin);
    wattroff(permWin, COLOR_PAIR(6) | A_BOLD);

    wattron(permWin, COLOR_PAIR(1) | A_BOLD);
    std::string title = "󰋊 Permissions & Ownership";
    mvwprintw(permWin, 1, 2, "%s", title.c_str());
    wattroff(permWin, COLOR_PAIR(1) | A_BOLD);

    std::string nameDisp = "File: " + filePath.filename().string();
    if ((int)nameDisp.length() > w - 6) {
      nameDisp = utf8_safe_truncate(nameDisp, w - 6);
    }
    mvwprintw(permWin, 3, 2, "%s", nameDisp.c_str());

    mvwprintw(permWin, 5, 16, "Read");
    mvwprintw(permWin, 5, 28, "Write");
    mvwprintw(permWin, 5, 40, "Execute");

    const char* rowLabels[3] = {"Owner:", "Group:", "Others:"};
    for (int r = 0; r < 3; ++r) {
      mvwprintw(permWin, 6 + r, 4, "%s", rowLabels[r]);
      for (int c = 0; c < 3; ++c) {
        int posX = 16 + c * 12;
        bool isSel = (activeRow == r && activeCol == c);

        if (isSel) {
          wattron(permWin, COLOR_PAIR(6) | A_BOLD);
        }
        mvwprintw(permWin, 6 + r, posX, "[%s]", grid[r][c] ? "X" : " ");
        if (isSel) {
          wattroff(permWin, COLOR_PAIR(6) | A_BOLD);
        }
      }
    }

    mvwprintw(permWin, 10, 4, "Owner:");
    if (activeRow == 3) {
      wattron(permWin, COLOR_PAIR(6) | A_BOLD);
    }
    mvwprintw(permWin, 10, 16, "%s (press Enter to Edit)", owner.c_str());
    if (activeRow == 3) {
      wattroff(permWin, COLOR_PAIR(6) | A_BOLD);
    }

    mvwprintw(permWin, 11, 4, "Group:");
    if (activeRow == 4) {
      wattron(permWin, COLOR_PAIR(6) | A_BOLD);
    }
    mvwprintw(permWin, 11, 16, "%s (press Enter to Edit)", group.c_str());
    if (activeRow == 4) {
      wattroff(permWin, COLOR_PAIR(6) | A_BOLD);
    }

    int btnY = h - 4;
    if (activeRow == 5 && activeCol == 0) {
      wattron(permWin, COLOR_PAIR(6) | A_BOLD);
    }
    mvwprintw(permWin, btnY, 15, "[ SAVE ]");
    if (activeRow == 5 && activeCol == 0) {
      wattroff(permWin, COLOR_PAIR(6) | A_BOLD);
    }

    if (activeRow == 5 && activeCol == 1) {
      wattron(permWin, COLOR_PAIR(6) | A_BOLD);
    }
    mvwprintw(permWin, btnY, 35, "[ CANCEL ]");
    if (activeRow == 5 && activeCol == 1) {
      wattroff(permWin, COLOR_PAIR(6) | A_BOLD);
    }

    wattron(permWin, A_DIM);
    mvwprintw(permWin, h - 2, 2, "[hjkl/Arrows] Move  [Space/Enter] Toggle  [Esc/q] Close");
    wattroff(permWin, A_DIM);

    wrefresh(permWin);

    int ch = wgetch(permWin);
    if (ch == ERR)
      continue;
    if (ch == 'q' || ch == 27) {
      break;
    }
    if (ch == 'j' || ch == KEY_DOWN) {
      activeRow = (activeRow + 1) % 6;
    }
    if (ch == 'k' || ch == KEY_UP) {
      activeRow = (activeRow + 5) % 6;
    }
    if (ch == 'h' || ch == KEY_LEFT) {
      if (activeRow < 3) {
        activeCol = (activeCol + 2) % 3;
      } else if (activeRow == 5) {
        activeCol = (activeCol + 1) % 2;
      }
    }
    if (ch == 'l' || ch == KEY_RIGHT) {
      if (activeRow < 3) {
        activeCol = (activeCol + 1) % 3;
      } else if (activeRow == 5) {
        activeCol = (activeCol + 1) % 2;
      }
    }
    if (ch == ' ') {
      if (activeRow < 3) {
        grid[activeRow][activeCol] = !grid[activeRow][activeCol];
      }
    }
    if (ch == 10) {
      if (activeRow < 3) {
        grid[activeRow][activeCol] = !grid[activeRow][activeCol];
      } else if (activeRow == 3) {
        std::string val = promptInput("New Owner", owner);
        if (!val.empty())
          owner = val;
      } else if (activeRow == 4) {
        std::string val = promptInput("New Group", group);
        if (!val.empty())
          group = val;
      } else if (activeRow == 5) {
        if (activeCol == 0) {
          fs::perms newPerms = fs::perms::none;
          if (grid[0][0])
            newPerms |= fs::perms::owner_read;
          if (grid[0][1])
            newPerms |= fs::perms::owner_write;
          if (grid[0][2])
            newPerms |= fs::perms::owner_exec;

          if (grid[1][0])
            newPerms |= fs::perms::group_read;
          if (grid[1][1])
            newPerms |= fs::perms::group_write;
          if (grid[1][2])
            newPerms |= fs::perms::group_exec;

          if (grid[2][0])
            newPerms |= fs::perms::others_read;
          if (grid[2][1])
            newPerms |= fs::perms::others_write;
          if (grid[2][2])
            newPerms |= fs::perms::others_exec;

          try {
            fs::permissions(filePath, newPerms, fs::perm_options::replace);
          } catch (const std::exception& e) {
            setStatus("Error setting permissions: " + std::string(e.what()));
            break;
          }

          uid_t newUid = -1;
          gid_t newGid = -1;

          if (!owner.empty()) {
            struct passwd* pw = getpwnam(owner.c_str());
            if (pw) {
              newUid = pw->pw_uid;
            } else {
              try {
                newUid = std::stoi(owner);
              } catch (...) {
                setStatus("Error: Invalid owner name/UID");
                break;
              }
            }
          }

          if (!group.empty()) {
            struct group* gr = getgrnam(group.c_str());
            if (gr) {
              newGid = gr->gr_gid;
            } else {
              try {
                newGid = std::stoi(group);
              } catch (...) {
                setStatus("Error: Invalid group name/GID");
                break;
              }
            }
          }

          if (chown(filePath.c_str(), newUid, newGid) != 0) {
            if (errno == EPERM) {
              setStatus("Error: Permission denied (run as root)");
            } else {
              setStatus("Error: Failed to change owner/group: " + std::string(strerror(errno)));
            }
          } else {
            setStatus("Updated permissions & ownership successfully");
          }
          break;
        } else {
          break;
        }
      }
    }
  }

  delwin(permWin);
  updateLayout();
}

std::string FileManager::getSystemClipboardText() {
  std::string cmd = "(wl-paste 2>/dev/null || xclip -selection clipboard -o 2>/dev/null || "
                    "pbpaste 2>/dev/null)";
  FILE* pipe = popen(cmd.c_str(), "r");
  if (!pipe)
    return "";
  char buf[512];
  std::string result = "";
  while (fgets(buf, sizeof(buf), pipe) != nullptr) {
    result += buf;
  }
  pclose(pipe);

  std::string clean = "";
  for (char c : result) {
    if (c != '\r' && c != '\n') {
      clean += c;
    }
  }
  return clean;
}

FileStyle FileManager::getPromptFileStyle(const std::string& input) {
  std::string s = input;
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.pop_back();
  }
  if (s.empty()) {
    return {2, "\xef\x85\x9b"};
  }

  bool isDir = (s.back() == '/' || s.back() == '\\');
  if (isDir) {
    while (!s.empty() && (s.back() == '/' || s.back() == '\\')) {
      s.pop_back();
    }
    size_t slashPos = s.find_last_of("/\\");
    std::string dirName = (slashPos != std::string::npos) ? s.substr(slashPos + 1) : s;
    FileStyle fsStyle = getFileStyle(dirName, "", true, false);
    return fsStyle;
  } else {
    size_t slashPos = s.find_last_of("/\\");
    std::string filename = (slashPos != std::string::npos) ? s.substr(slashPos + 1) : s;
    if (filename.empty()) {
      return {2, "\xef\x85\x9b"};
    }
    fs::path p(filename);
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    FileStyle fsStyle = getFileStyle(filename, ext, false, false);
    return fsStyle;
  }
}

std::pair<std::string, int> FileManager::getPromptTypeIconAndColor(const std::string& input) {
  FileStyle style = getPromptFileStyle(input);
  std::string icon = style.icon ? style.icon : "";
  while (!icon.empty() && (icon.back() == ' ' || icon.back() == '\t')) {
    icon.pop_back();
  }
  if (icon.empty() || icon == "") {
    icon = "\xef\x85\x9b"; // 
  } else if (icon == "" || icon == "") {
    icon = "\xee\x97\xbf"; // 
  }

  int colorPair = (style.pair > 0 && style.pair != 2) ? style.pair : 18;
  return {icon, colorPair};
}

std::string FileManager::getPromptTypeIcon(const std::string& input) {
  return getPromptTypeIconAndColor(input).first;
}

std::string FileManager::promptInput(const std::string& prompt, const std::string& defaultVal,
                        bool dynamicTypeIcon, const std::string& staticIcon) {
  clearDirectRender();

  int h = 3;
  int w = std::min(width - 4, std::max((int)prompt.length() + 16, 54));
  int y = (height - h) / 2;
  int x = (width - w) / 2;
  if (x < 1)
    x = 1;
  if (y < 1)
    y = 1;

  WINDOW* win = newwin(h, w, y, x);
  if (!win)
    return defaultVal;
  keypad(win, TRUE);

  std::string input = defaultVal;
  int cursorIdx = defaultVal.length();
  int inputFieldX = 1;
  int inputFieldY = 1;
  int maxInputW = w - 2;

  timeout(-1);
  noecho();
  curs_set(1);

  auto drawBorderAndIcon = [&](const std::string& currentInput) {
    wattron(win, COLOR_PAIR(18) | A_BOLD);

    // Top line: ╭Create:──────────────────────╮
    mvwaddstr(win, 0, 0, "╭");
    std::string displayPrompt = prompt;
    if ((int)displayPrompt.length() > w - 4) {
      displayPrompt = displayPrompt.substr(0, w - 4);
    }
    mvwaddstr(win, 0, 1, displayPrompt.c_str());
    int promptLen = (int)displayPrompt.length();
    for (int c = 1 + promptLen; c < w - 1; ++c) {
      mvwaddstr(win, 0, c, "─");
    }
    mvwaddstr(win, 0, w - 1, "╮");

    // Side borders
    mvwaddstr(win, 1, 0, "│");
    mvwaddstr(win, 1, w - 1, "│");

    // Bottom line: ╰──────────────────────[icon] ╯
    mvwaddstr(win, 2, 0, "╰");
    for (int c = 1; c < w - 1; ++c) {
      mvwaddstr(win, 2, c, "─");
    }
    mvwaddstr(win, 2, w - 1, "╯");

    std::string iconToDisplay = "";
    if (dynamicTypeIcon) {
      iconToDisplay = getPromptTypeIcon(currentInput);
    } else if (!staticIcon.empty()) {
      iconToDisplay = staticIcon;
      while (!iconToDisplay.empty() &&
             (iconToDisplay.back() == ' ' || iconToDisplay.back() == '\t')) {
        iconToDisplay.pop_back();
      }
    }

    if (!iconToDisplay.empty() && w >= 8) {
      mvwaddstr(win, 2, w - 3, iconToDisplay.c_str());
      mvwaddstr(win, 2, w - 2, " ");
      mvwaddstr(win, 2, w - 1, "╯");
    }

    wattroff(win, COLOR_PAIR(18) | A_BOLD);
  };

  while (true) {
    drawBorderAndIcon(input);

    wmove(win, inputFieldY, inputFieldX);
    for (int i = 0; i < maxInputW; ++i) {
      waddch(win, ' ');
    }

    int startIdx = 0;
    if (cursorIdx >= maxInputW) {
      startIdx = cursorIdx - maxInputW + 1;
    }
    std::string visibleInput = input.substr(startIdx);
    if ((int)visibleInput.length() > maxInputW) {
      visibleInput = visibleInput.substr(0, maxInputW);
    }
    wattron(win, COLOR_PAIR(1));
    mvwprintw(win, inputFieldY, inputFieldX, "%s", visibleInput.c_str());
    wattroff(win, COLOR_PAIR(1));
    wattron(win, COLOR_PAIR(18) | A_BOLD);
    mvwaddstr(win, 1, w - 1, "│");
    wattroff(win, COLOR_PAIR(18) | A_BOLD);

    int cursorCol = inputFieldX + (cursorIdx - startIdx);
    if (cursorCol >= w - 1)
      cursorCol = w - 2;
    wmove(win, inputFieldY, cursorCol);
    wrefresh(win);

    int ch = wgetch(win);
    if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
      break;
    } else if (ch == KEY_RESIZE) {
      getmaxyx(stdscr, height, width);
      w = std::min(width - 4, std::max((int)prompt.length() + 16, 54));
      y = (height - h) / 2;
      x = (width - w) / 2;
      if (x < 1)
        x = 1;
      if (y < 1)
        y = 1;
      wresize(win, h, w);
      mvwin(win, y, x);
      maxInputW = w - 2;
      touchwin(stdscr);
      refresh();
    } else if (ch == 27) {
      nodelay(win, TRUE);
      int ch1 = wgetch(win);
      if (ch1 == ERR) {
        nodelay(win, FALSE);
        input = "";
        break;
      }
      int ch2 = wgetch(win);
      int ch3 = wgetch(win);
      int ch4 = wgetch(win);
      int ch5 = wgetch(win);
      nodelay(win, FALSE);

      if (ch1 == '[' && ch2 == '2' && ch3 == '0' && ch4 == '0' && ch5 == '~') {
        std::string pastedData = "";
        while (true) {
          int c = wgetch(win);
          if (c == ERR) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            c = wgetch(win);
            if (c == ERR)
              break;
          }
          if (c == 27) {
            nodelay(win, TRUE);
            int e1 = wgetch(win);
            int e2 = wgetch(win);
            int e3 = wgetch(win);
            int e4 = wgetch(win);
            int e5 = wgetch(win);
            nodelay(win, FALSE);
            if (e1 == '[' && e2 == '2' && e3 == '0' && e4 == '1' && e5 == '~') {
              break;
            } else {
              if (c >= 32 && c <= 126)
                pastedData += (char)c;
              if (e1 >= 32 && e1 <= 126)
                pastedData += (char)e1;
              if (e2 >= 32 && e2 <= 126)
                pastedData += (char)e2;
              if (e3 >= 32 && e3 <= 126)
                pastedData += (char)e3;
              if (e4 >= 32 && e4 <= 126)
                pastedData += (char)e4;
              if (e5 >= 32 && e5 <= 126)
                pastedData += (char)e5;
            }
          } else if ((c >= 32 && c <= 126) || (c >= 128 && c <= 255)) {
            pastedData += (char)c;
          }
        }
        if (!pastedData.empty()) {
          if (input.length() + pastedData.length() <= 255) {
            input.insert(cursorIdx, pastedData);
            cursorIdx += pastedData.length();
          }
        }
      }
    } else if (ch == 22 || ch == 25) { // Ctrl+V or Ctrl+Y -> Clipboard Paste
      std::string pasted = getSystemClipboardText();
      if (!pasted.empty()) {
        if (input.length() + pasted.length() <= 255) {
          input.insert(cursorIdx, pasted);
          cursorIdx += pasted.length();
        }
      }
    } else if (ch == 21) { // Ctrl+U -> Clear prompt
      input = "";
      cursorIdx = 0;
    } else if (ch == 23) { // Ctrl+W -> Delete word backwards
      if (cursorIdx > 0 && !input.empty()) {
        int end = cursorIdx;
        while (cursorIdx > 0 && input[cursorIdx - 1] == ' ')
          cursorIdx--;
        while (cursorIdx > 0 && input[cursorIdx - 1] != ' ')
          cursorIdx--;
        input.erase(cursorIdx, end - cursorIdx);
      }
    } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
      if (cursorIdx > 0 && !input.empty()) {
        int count = 1;
        while (cursorIdx - count > 0 &&
               (static_cast<unsigned char>(input[cursorIdx - count]) & 0xC0) == 0x80) {
          count++;
        }
        input.erase(cursorIdx - count, count);
        cursorIdx -= count;
      }
    } else if (ch == KEY_DC) {
      if (cursorIdx < (int)input.length()) {
        int count = 1;
        while (cursorIdx + count < (int)input.length() &&
               (static_cast<unsigned char>(input[cursorIdx + count]) & 0xC0) == 0x80) {
          count++;
        }
        input.erase(cursorIdx, count);
      }
    } else if (ch == KEY_LEFT) {
      if (cursorIdx > 0) {
        do {
          cursorIdx--;
        } while (cursorIdx > 0 && (static_cast<unsigned char>(input[cursorIdx]) & 0xC0) == 0x80);
      }
    } else if (ch == KEY_RIGHT) {
      if (cursorIdx < (int)input.length()) {
        do {
          cursorIdx++;
        } while (cursorIdx < (int)input.length() &&
                 (static_cast<unsigned char>(input[cursorIdx]) & 0xC0) == 0x80);
      }
    } else if (ch == KEY_HOME || ch == 1) {
      cursorIdx = 0;
    } else if (ch == KEY_END || ch == 5) {
      cursorIdx = input.length();
    } else if ((ch >= 32 && ch <= 126) || (ch >= 128 && ch <= 255)) {
      if (input.length() < 255) {
        input.insert(cursorIdx, 1, (char)ch);
        cursorIdx++;
      }
    }
  }

  curs_set(0);
  timeout(50);
  delwin(win);

  updateLayout();
  return input;
}

void FileManager::drawDevicesOverlay() {
  clearDirectRender();
  std::vector<DeviceInfo> devices = detectDevices();

  int h = 18;
  int w = 66;
  if (h > height - 4)
    h = height - 4;
  if (w > width - 4)
    w = width - 4;
  if (h < 6)
    h = 6;
  if (w < 20)
    w = 20;

  int startY = (height - h) / 2;
  int startX = (width - w) / 2;

  WINDOW* devWin = newwin(h, w, startY, startX);
  keypad(devWin, TRUE);
  wtimeout(devWin, 200);

  size_t selectedDeviceIndex = 0;

  while (true) {
    werase(devWin);
    wattron(devWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(devWin);
    wattroff(devWin, COLOR_PAIR(6) | A_BOLD);

    wattron(devWin, COLOR_PAIR(1) | A_BOLD);
    std::string title = "󰋊 Devices & External Storage";
    if ((int)title.length() > w - 6) {
      title = utf8_safe_truncate(title, w - 6);
    }
    mvwprintw(devWin, 1, 2, "%s", title.c_str());
    wattroff(devWin, COLOR_PAIR(1) | A_BOLD);

    if (devices.empty()) {
      wattron(devWin, A_ITALIC | COLOR_PAIR(27));
      mvwprintw(devWin, h / 2, (w - 20) / 2, "No devices detected");
      wattroff(devWin, A_ITALIC | COLOR_PAIR(27));
    } else {
      int maxLines = h - 5;
      for (int i = 0; i < maxLines && i < (int)devices.size(); ++i) {
        const auto& dev = devices[i];
        bool isSel = (i == (int)selectedDeviceIndex);
        int lineY = 3 + i;

        if (isSel) {
          wattron(devWin, COLOR_PAIR(6) | A_BOLD);
          for (int j = 1; j < w - 1; ++j) {
            mvwaddch(devWin, lineY, j, ' ');
          }
          wmove(devWin, lineY, 1);
          waddstr(devWin, "┃");
        } else {
          wmove(devWin, lineY, 2);
        }

        std::string icon = "󰋊";
        if (dev.type == "MTP") {
          icon = "";
        } else if (dev.unixDevice.rfind("/dev/sd", 0) == 0 ||
                   dev.unixDevice.rfind("/dev/mmcblk", 0) == 0) {
          icon = "󰕓";
        }

        std::string status = dev.isMounted ? "Mounted" : "Unmounted";
        std::string devName = dev.name;
        int maxNameW = w - 24;
        if (maxNameW < 10)
          maxNameW = 10;
        if ((int)devName.length() > maxNameW) {
          devName = utf8_safe_truncate(devName, maxNameW - 3);
        }

        if (isSel) {
          wattron(devWin, COLOR_PAIR(6) | A_BOLD);
          wprintw(devWin, " %s  %-20s  [%s]", icon.c_str(), devName.c_str(), status.c_str());
          wattroff(devWin, COLOR_PAIR(6) | A_BOLD);
        } else {
          int color = dev.isMounted ? 7 : 2;
          wattron(devWin, COLOR_PAIR(color));
          wprintw(devWin, " %s  %-20s", icon.c_str(), devName.c_str());
          wattroff(devWin, COLOR_PAIR(color));

          wattron(devWin, A_DIM);
          wprintw(devWin, "  [%s]", status.c_str());
          wattroff(devWin, A_DIM);
        }

        if (dev.isMounted && !dev.mountPath.empty()) {
          std::string pathStr = dev.mountPath;
          int availSpace = w - 40;
          if (availSpace > 5) {
            if ((int)pathStr.length() > availSpace) {
              pathStr = utf8_safe_truncate_left(pathStr, availSpace - 3);
            }
            wattron(devWin, A_DIM);
            mvwprintw(devWin, lineY, w - pathStr.length() - 2, "%s", pathStr.c_str());
            wattroff(devWin, A_DIM);
          }
        }
      }
    }

    std::string instr = "[Enter] Open/Mount  [m] Mount  [u] Unmount  [Esc/q] Close";
    if ((int)instr.length() > w - 4) {
      instr = "[Enter] Open  [m] Mount  [u] Unmount  [Esc] Close";
      if ((int)instr.length() > w - 4) {
        instr = "[Ent]Open [m]Mnt [u]Unmnt [Esc]Cls";
        if ((int)instr.length() > w - 4) {
          instr = "Ent:Open m:Mnt u:Unmnt";
        }
      }
    }
    wattron(devWin, A_DIM);
    mvwprintw(devWin, h - 2, 2, "%s", instr.c_str());
    wattroff(devWin, A_DIM);

    wrefresh(devWin);

    int ch = wgetch(devWin);
    if (ch == ERR) {
      if (devicesTriggered) {
        devicesTriggered = false;
        devices = detectDevices();
      }
      continue;
    }
    if (ch == 'q' || ch == 27) {
      break;
    }
    if (ch == 'j' || ch == KEY_DOWN) {
      if (!devices.empty() && selectedDeviceIndex < devices.size() - 1) {
        selectedDeviceIndex++;
      }
    }
    if (ch == 'k' || ch == KEY_UP) {
      if (selectedDeviceIndex > 0) {
        selectedDeviceIndex--;
      }
    }
    if (ch == 'm') {
      if (!devices.empty() && selectedDeviceIndex < devices.size()) {
        const auto& dev = devices[selectedDeviceIndex];
        if (!dev.isMounted) {
          mountDevice(dev);
          devices = detectDevices();
        } else {
          setStatus(dev.name + " is already mounted");
        }
      }
    }
    if (ch == 'u') {
      if (!devices.empty() && selectedDeviceIndex < devices.size()) {
        const auto& dev = devices[selectedDeviceIndex];
        if (dev.isMounted) {
          unmountDevice(dev);
          if (!dev.mountPath.empty() &&
              (currentPath == dev.mountPath || isDescendant(currentPath, dev.mountPath))) {
            const char* home = getenv("HOME");
            changeDirectory(home ? fs::path(home) : fs::path("/"), true);
            reloadAll();
          }
          devices = detectDevices();
        } else {
          setStatus(dev.name + " is not mounted");
        }
      }
    }
    if (ch == 10) {
      if (!devices.empty() && selectedDeviceIndex < devices.size()) {
        auto dev = devices[selectedDeviceIndex];
        if (!dev.isMounted) {
          mountDevice(dev);
          devices = detectDevices();
          if (selectedDeviceIndex < devices.size()) {
            dev = devices[selectedDeviceIndex];
          }
        }
        if (dev.isMounted && !dev.mountPath.empty()) {
          clearDirectRender();
          changeDirectory(dev.mountPath, true);
          reloadAll();
          break;
        }
      }
    }
  }

  delwin(devWin);
  updateLayout();
}

FileManager::FileDetails FileManager::getFileDetails(const fs::path& p) {
  FileDetails details;
  details.name = p.filename().string();
  try {
    details.absolutePath = fs::absolute(p).string();
  } catch (...) {
    details.absolutePath = p.string();
  }

  struct stat st;
  if (lstat(details.absolutePath.c_str(), &st) != 0) {
    if (lstat(p.string().c_str(), &st) != 0) {
      details.type = "Unknown";
      details.permissionsSymbolic = "???";
      details.permissionsOctal = "???";
      details.ownerName = "unknown";
      details.groupName = "unknown";
      details.size = 0;
      return details;
    }
  }

  details.isDir = S_ISDIR(st.st_mode);
  if (S_ISLNK(st.st_mode)) {
    details.type = "Symbolic Link";
    details.isSymlink = true;
    details.isDir = false;
    try {
      details.symlinkTarget = fs::read_symlink(p).string();
    } catch (...) {
      details.symlinkTarget = "Unknown";
    }
  } else if (S_ISREG(st.st_mode)) {
    details.type = "Regular File";
  } else if (S_ISDIR(st.st_mode)) {
    details.type = "Directory";
  } else if (S_ISCHR(st.st_mode)) {
    details.type = "Character Device";
  } else if (S_ISBLK(st.st_mode)) {
    details.type = "Block Device";
  } else if (S_ISFIFO(st.st_mode)) {
    details.type = "FIFO (Named Pipe)";
  } else if (S_ISSOCK(st.st_mode)) {
    details.type = "Socket";
  } else {
    details.type = "Unknown";
  }

  char perm[11];
  perm[0] = S_ISLNK(st.st_mode)    ? 'l'
            : S_ISDIR(st.st_mode)  ? 'd'
            : S_ISCHR(st.st_mode)  ? 'c'
            : S_ISBLK(st.st_mode)  ? 'b'
            : S_ISFIFO(st.st_mode) ? 'p'
            : S_ISSOCK(st.st_mode) ? 's'
                                   : '-';
  perm[1] = (st.st_mode & S_IRUSR) ? 'r' : '-';
  perm[2] = (st.st_mode & S_IWUSR) ? 'w' : '-';
  perm[3] = (st.st_mode & S_IXUSR) ? 'x' : '-';
  perm[4] = (st.st_mode & S_IRGRP) ? 'r' : '-';
  perm[5] = (st.st_mode & S_IWGRP) ? 'w' : '-';
  perm[6] = (st.st_mode & S_IXGRP) ? 'x' : '-';
  perm[7] = (st.st_mode & S_IROTH) ? 'r' : '-';
  perm[8] = (st.st_mode & S_IWOTH) ? 'w' : '-';
  perm[9] = (st.st_mode & S_IXOTH) ? 'x' : '-';
  perm[10] = '\0';

  if (st.st_mode & S_ISUID)
    perm[3] = (st.st_mode & S_IXUSR) ? 's' : 'S';
  if (st.st_mode & S_ISGID)
    perm[6] = (st.st_mode & S_IXGRP) ? 's' : 'S';
  if (st.st_mode & S_ISVTX)
    perm[9] = (st.st_mode & S_IXOTH) ? 't' : 'T';

  details.permissionsSymbolic = perm;

  char oct[8];
  snprintf(oct, sizeof(oct), "0%o", st.st_mode & 07777);
  details.permissionsOctal = oct;

  details.size = st.st_size;
  if (details.isDir) {
    bool cached = false;
    {
      std::lock_guard<std::mutex> lock(cacheMutex);
      auto it = dirSizeCache.find(details.absolutePath);
      if (it != dirSizeCache.end()) {
        details.size = it->second;
        cached = true;
      } else {
        it = dirSizeCache.find(p.string());
        if (it != dirSizeCache.end()) {
          details.size = it->second;
          cached = true;
        }
      }
    }

    if (!cached) {
      if (details.absolutePath.find("/gvfs/") != std::string::npos) {
        details.size = 0;
      } else {
        details.size = SIZE_CALCULATING;
        std::lock_guard<std::mutex> qLock(queueMutex);
        bool alreadyQueued = false;
        for (const auto& job : sizeQueue) {
          if (job.path == p) {
            alreadyQueued = true;
            break;
          }
        }
        if (!alreadyQueued) {
          sizeQueue.push_back({p, currentViewId.load()});
          queueCv.notify_one();
        }
      }
    }
  }

  details.uid = st.st_uid;
  struct passwd* pw = getpwuid(st.st_uid);
  if (pw) {
    details.ownerName = pw->pw_name;
  } else {
    details.ownerName = std::to_string(st.st_uid);
  }

  details.gid = st.st_gid;
  struct group* gr = getgrgid(st.st_gid);
  if (gr) {
    details.groupName = gr->gr_name;
  } else {
    details.groupName = std::to_string(st.st_gid);
  }

  auto formatTime = [](time_t t) -> std::string {
    struct tm ltime{};
    if (localtime_r(&t, &ltime) == nullptr)
      return "Unknown";
    char buffer[64];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %I:%M:%S %p", &ltime);
    return std::string(buffer);
  };

  details.accessTime = formatTime(st.st_atime);
  details.modifyTime = formatTime(st.st_mtime);
  details.statusChangeTime = formatTime(st.st_ctime);

  return details;
}

void FileManager::showFileDetails() {
  clearDirectRender();
  if (currentFiles.empty() || selectedIndex >= currentFiles.size()) {
    setStatus("No file selected");
    return;
  }
  const auto& file = currentFiles[selectedIndex];
  FileDetails details = getFileDetails(file.path);

  int h = details.isSymlink ? 17 : 16;
  int w = 70;
  if (w > width - 4)
    w = width - 4;
  if (h > height - 2)
    h = height - 2;
  if (w < 10)
    w = 10;
  if (h < 5)
    h = 5;

  int startY = (height - h) / 2;
  int startX = (width - w) / 2;
  if (startY < 0)
    startY = 0;
  if (startX < 0)
    startX = 0;

  WINDOW* detWin = newwin(h, w, startY, startX);
  if (!detWin)
    return;

  wattron(detWin, COLOR_PAIR(6) | A_BOLD);
  drawRoundedBox(detWin);
  wattroff(detWin, COLOR_PAIR(6) | A_BOLD);

  auto printField = [&](int row, const std::string& label, const std::string& val,
                        int valColorPair) {
    mvwprintw(detWin, row, 2, "%-15s", label.c_str());
    int maxValW = w - 20;
    if (maxValW < 5)
      maxValW = 5;
    std::string showVal = val;
    if ((int)showVal.length() > maxValW) {
      int subLen = maxValW - 3;
      if (subLen < 1)
        subLen = 1;
      showVal = utf8_safe_truncate(showVal, subLen);
    }
    wattron(detWin, COLOR_PAIR(valColorPair));
    mvwprintw(detWin, row, 18, "%s", showVal.c_str());
    wattroff(detWin, COLOR_PAIR(valColorPair));
  };

  keypad(detWin, TRUE);
  wtimeout(detWin, 200);

  while (true) {
    werase(detWin);
    wattron(detWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(detWin);
    wattroff(detWin, COLOR_PAIR(6) | A_BOLD);

    wattron(detWin, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(detWin, 1, 2, "󰋽 File Information");
    wattroff(detWin, COLOR_PAIR(1) | A_BOLD);

    if (details.isDir && details.size == SIZE_CALCULATING) {
      std::lock_guard<std::mutex> lock(cacheMutex);
      auto it = dirSizeCache.find(details.absolutePath);
      if (it != dirSizeCache.end()) {
        details.size = it->second;
      } else {
        it = dirSizeCache.find(file.path.string());
        if (it != dirSizeCache.end()) {
          details.size = it->second;
        } else if (selectedIndex < currentFiles.size()) {
          it = dirSizeCache.find(currentFiles[selectedIndex].path.string());
          if (it != dirSizeCache.end()) {
            details.size = it->second;
          }
        }
      }
    }

    int row = 3;
    printField(row++, "Name:", details.name, details.isDir ? 1 : 2);
    printField(row++, "Path:", details.absolutePath, 2);

    if (details.isSymlink) {
      printField(row++, "Target:", details.symlinkTarget, 4);
    }

    printField(row++, "Type:", details.type, 2);

    std::string sizeStr;
    if (details.isDir && details.absolutePath.find("/gvfs/") != std::string::npos) {
      sizeStr = "DIR (size calculation skipped for MTP)";
    } else if (details.size == SIZE_CALCULATING) {
      sizeStr = "Calculating...";
    } else {
      sizeStr = formatSize(details.size) + " (" + std::to_string(details.size) + " bytes)";
    }
    printField(row++, "Size:", sizeStr, 2);

    std::string permStr = details.permissionsSymbolic + " (" + details.permissionsOctal + ")";
    printField(row++, "Permissions:", permStr, 5);

    std::string ownerStr = details.ownerName + " (" + std::to_string(details.uid) + ")";
    printField(row++, "Owner:", ownerStr, 2);

    std::string groupStr = details.groupName + " (" + std::to_string(details.gid) + ")";
    printField(row++, "Group:", groupStr, 2);

    printField(row++, "Accessed:", details.accessTime, 2);
    printField(row++, "Modified:", details.modifyTime, 2);
    printField(row++, "Changed:", details.statusChangeTime, 2);

    wattron(detWin, A_DIM);
    mvwprintw(detWin, h - 2, 2, "Press any key to close...");
    wattroff(detWin, A_DIM);

    wrefresh(detWin);

    int ch = wgetch(detWin);
    if (ch != ERR) {
      break;
    }
  }

  delwin(detWin);
}

FileManager::HelpLayout FileManager::computeHelpLayout(int termW, int termH) {
  HelpLayout hl;
  int safeW = std::max(1, termW);
  int safeH = std::max(1, termH);

  int availW = (safeW >= 12) ? (safeW - 4) : safeW;
  int availH = (safeH >= 10) ? (safeH - 4) : safeH;

  if (availW >= 110) {
    hl.w = std::min(availW, 118);
  } else if (availW >= 44) {
    hl.w = std::min(availW, 78);
  } else {
    hl.w = std::max(1, safeW - 2);
  }
  if (hl.w > safeW)
    hl.w = safeW;

  int maxDesiredH = (hl.w >= 110) ? 35 : 34;
  hl.h = std::min(availH, maxDesiredH);
  if (hl.h < 14 && safeH >= 10)
    hl.h = safeH - 2;
  if (hl.h > safeH)
    hl.h = safeH;

  hl.startX = std::max(0, (safeW - hl.w) / 2);
  hl.startY = std::max(0, (safeH - hl.h) / 2);

  hl.twoCol = (hl.w >= 110);
  hl.midCol = hl.twoCol ? (hl.w / 2) : 0;

  // Row 0: top border, Row 1: title, Row 2: ├┬┤ divider, Row 3: col headers, Row 4: ├┼┤ divider
  hl.firstItemRow = 5;
  hl.footerDividerRow = (hl.h >= 11) ? (hl.h - 3) : -1;
  int contentEndExclusive = (hl.footerDividerRow > 0) ? hl.footerDividerRow : std::max(hl.firstItemRow, hl.h - 2);
  hl.displayRows = std::max(1, contentEndExclusive - hl.firstItemRow);

  int sampleColW = hl.twoCol ? (hl.midCol - 3) : (hl.w - 4);
  if (sampleColW >= 48) {
    hl.keyFieldW = 16;
    hl.showArrow = true;
  } else if (sampleColW >= 34) {
    hl.keyFieldW = 12;
    hl.showArrow = true;
  } else {
    hl.keyFieldW = std::max(5, sampleColW / 3);
    hl.showArrow = (sampleColW >= 28);
  }
  return hl;
}

void FileManager::drawHelpOverlay() {
  clearDirectRender();

  struct HelpItem {
    std::string key;
    std::string desc;
  };

  std::vector<HelpItem> leftItems = {{"j / k , ↓ / ↑", "Navigate files / items up & down"},
                                     {"PgUp / PgDn", "Page up / down file list"},
                                     {"h / l , ← / →", "Parent dir / Open / Enter archive"},
                                     {"Enter", "Open file or enter / jump to pin"},
                                      {"O", "Open with compatible application"},
                                     {"g / G / Home/End", "Jump to top / bottom of list"},
                                     {"Ctrl+O / P", "Directory history back / forward"},
                                     {"H", "Directory history jump list"},
                                     {"Space / v", "Select item (Space: next, v: stay)"},
                                     {"Shift+Tab", "Toggle select & stay on current"},
                                     {"a", "Select all items in directory"},
                                     {"Esc", "Clear selection & inline preview"},
                                     {"y", "Copy selected (or hovered) items"},
                                     {"x", "Cut selected (or hovered) items"},
                                     {"p", "Paste copied or cut items"},
                                     {"Y", "Paste as symbolic link"},
                                     {"c", "Copy full file path to clipboard"},
                                     {"d / Delete", "Trash item (or unpin in Pinned)"},
                                     {"D", "Delete permanently (bypass trash)"},
                                     {"T", "Toggle trash manager mode"},
                                     {"u", "Undo rename / move / paste / trash"},
                                     {"R", "Redo last undone file operation"},
                                     {"r", "Rename item (or restore in trash)"},
                                     {"e / E", "Extract member / whole archive (or empty trash)"},
                                     {"n", "Create file (name) or dir (name/)"},
                                     {"z", "Compress to zip archive"},
                                     {"Z", "Frecency jump to directory (zoxide)"},
                                     {"Ctrl+D", "Drag & drop out files (ripdrag)"},
                                     {"U", "Visual disk usage (ncdu mode)"},
                                     {".", "Toggle hidden (dot) files"}};

  std::vector<HelpItem> rightItems = {{"s", "Cycle sorting (name/size/time/ext)"},
                                      {"/", "Live text search in files (ripgrep)"},
                                      {"f", "Fuzzy file finder (fzf)"},
                                      {"w", "Background tasks manager"},
                                      {"i", "File information & metadata"},
                                      {"I", "Edit file permissions (chmod)"},
                                      {"m", "Mounts & storage devices"},
                                      {":", "Execute shell command (:!cmd)"},
                                      {"P", "Pin / bookmark current directory"},
                                      {"Tab", "Switch pane / bookmarks focus"},
                                      {"V", "Toggle 2D Grid / Columns view"},
                                      {"F2", "Toggle dual-pane mode"},
                                      {"F3", "Toggle preview pane visibility"},
                                      {"F / F7", "Full-screen scrollable preview"},
                                      {"F4", "Toggle parent pane visibility"},
                                      {"F6", "Toggle bookmarks / pinned pane"},
                                      {"Ctrl+G", "Open lazygit (or grow dual split)"},
                                      {"Ctrl+B / H", "Shrink focused pane (dual-pane)"},
                                      {"Ctrl+E / Y", "Scroll preview pane down / up"},
                                      {"Mouse", "Wheel scrolls, click/dblclick acts"},
                                      {"t", "Create new tab"},
                                      {"W / Ctrl+W", "Close current tab"},
                                      {"[ / ]", "Previous / next tab"},
                                      {"1 - 9, 0", "Jump directly to tab 1 - 10"},
                                      {"F5 / Ctrl+R", "Refresh directory & reload icons"},
                                      {"C", "Confirm folder (chooser mode)"},
                                      {"?", "Toggle this keybindings help"},
                                      {"q / Q", "Quit (q: cd on exit, Q: stay)"}};

  std::vector<HelpItem> allItems = leftItems;
  allItems.insert(allItems.end(), rightItems.begin(), rightItems.end());
  const size_t totalShortcuts = leftItems.size() + rightItems.size();

  HelpLayout hl = computeHelpLayout(width, height);
  WINDOW* helpWin = newwin(hl.h, hl.w, hl.startY, hl.startX);
  if (!helpWin)
    return;

  keypad(helpWin, TRUE);
  wtimeout(helpWin, -1);

  int scrollOffset = 0;

  auto drawHLineWithJunction = [&](int row, const char* leftEdge, int junctionCol,
                                   const char* junctionGlyph, const char* rightEdge) {
    if (row <= 0 || row >= hl.h - 1)
      return;
    mvwaddstr(helpWin, row, 0, leftEdge);
    for (int c = 1; c < hl.w - 1; ++c) {
      mvwaddstr(helpWin, row, c, (junctionCol > 0 && c == junctionCol) ? junctionGlyph : "─");
    }
    mvwaddstr(helpWin, row, hl.w - 1, rightEdge);
  };

  auto printKeyLine = [&](int row, int colX, int colW, const HelpItem& item) {
    if (row < hl.firstItemRow || row >= hl.h - 1)
      return;
    if (hl.footerDividerRow > 0 && row >= hl.footerDividerRow)
      return;
    if (colW < 6)
      return;

    int keyW = std::min(hl.keyFieldW, std::max(4, colW / 2));
    std::string keyStr = item.key;
    int keyDispLen = (int)utf8_length(keyStr);
    if (keyDispLen > keyW) {
      keyStr = utf8_safe_truncate(keyStr, keyW);
      keyDispLen = (int)utf8_length(keyStr);
    }

    wattron(helpWin, COLOR_PAIR(18) | A_BOLD);
    mvwprintw(helpWin, row, colX, "%s", keyStr.c_str());
    for (int pad = keyDispLen; pad < keyW; ++pad) {
      waddch(helpWin, ' ');
    }
    wattroff(helpWin, COLOR_PAIR(18) | A_BOLD);

    const char* sep = hl.showArrow ? " → " : " ";
    int sepW = hl.showArrow ? 3 : 1;
    wattron(helpWin, A_DIM);
    mvwaddstr(helpWin, row, colX + keyW, sep);
    wattroff(helpWin, A_DIM);

    int descStartX = colX + keyW + sepW;
    int maxDescW = colW - (keyW + sepW);
    if (maxDescW > 0) {
      std::string descStr = item.desc;
      int descDispLen = (int)utf8_length(descStr);
      if (descDispLen > maxDescW) {
        descStr = utf8_safe_truncate(descStr, maxDescW);
        descDispLen = (int)utf8_length(descStr);
      }
      wattron(helpWin, COLOR_PAIR(2));
      mvwprintw(helpWin, row, descStartX, "%s", descStr.c_str());
      for (int pad = descDispLen; pad < maxDescW; ++pad) {
        waddch(helpWin, ' ');
      }
      wattroff(helpWin, COLOR_PAIR(2));
    }
  };

  while (true) {
    size_t totalItems =
        hl.twoCol ? std::max(leftItems.size(), rightItems.size()) : allItems.size();
    int maxScroll = (totalItems > (size_t)hl.displayRows) ? (int)(totalItems - hl.displayRows) : 0;
    if (scrollOffset > maxScroll)
      scrollOffset = maxScroll;
    if (scrollOffset < 0)
      scrollOffset = 0;

    werase(helpWin);

    // Outer border (unbroken rounded frame)
    wattron(helpWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(helpWin);
    wattroff(helpWin, COLOR_PAIR(6) | A_BOLD);

    // Row 1: Title & dynamic shortcut count badge
    std::string title = "󰘳 Fyzenor Keybindings";
    std::string badge = "[ " + std::to_string(totalShortcuts) + " Shortcuts ]";
    int maxTitleW = std::max(4, hl.w - 4);
    bool showBadge = (hl.w >= (int)utf8_length(title) + (int)badge.length() + 8);
    if (showBadge) {
      maxTitleW = hl.w - (int)badge.length() - 6;
    }
    if ((int)utf8_length(title) > maxTitleW) {
      title = utf8_safe_truncate(title, maxTitleW);
    }
    wattron(helpWin, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(helpWin, 1, 2, "%s", title.c_str());
    wattroff(helpWin, COLOR_PAIR(1) | A_BOLD);

    if (showBadge) {
      wattron(helpWin, COLOR_PAIR(24) | A_BOLD);
      mvwprintw(helpWin, 1, hl.w - 2 - (int)badge.length(), "%s", badge.c_str());
      wattroff(helpWin, COLOR_PAIR(24) | A_BOLD);
    }

    if (hl.twoCol) {
      // Seamless header box: ├─────┬─────┤ on Row 2, column titles + │ on Row 3, ├─────┼─────┤ on Row 4
      wattron(helpWin, COLOR_PAIR(6) | A_BOLD);
      drawHLineWithJunction(2, "├", hl.midCol, "┬", "┤");
      mvwaddstr(helpWin, 3, hl.midCol, "│");
      drawHLineWithJunction(4, "├", hl.midCol, "┼", "┤");
      int maxContentRow =
          (hl.footerDividerRow > 0) ? (hl.footerDividerRow - 1) : std::max(4, hl.h - 3);
      for (int r = hl.firstItemRow; r <= maxContentRow; ++r) {
        mvwaddstr(helpWin, r, hl.midCol, "│");
      }
      if (hl.footerDividerRow > 0) {
        drawHLineWithJunction(hl.footerDividerRow, "├", hl.midCol, "┴", "┤");
      }
      wattroff(helpWin, COLOR_PAIR(6) | A_BOLD);

      // Column headers
      wattron(helpWin, COLOR_PAIR(18) | A_BOLD);
      std::string leftHeader = "Navigation & File Operations";
      int leftHdrW = std::max(1, hl.midCol - 3);
      if ((int)utf8_length(leftHeader) > leftHdrW) {
        leftHeader = utf8_safe_truncate(leftHeader, leftHdrW);
      }
      mvwprintw(helpWin, 3, 2, "%s", leftHeader.c_str());

      std::string rightHeader = "Views, Panes, Tabs & System";
      int rightHdrW = std::max(1, (hl.w - 2) - (hl.midCol + 2));
      if ((int)utf8_length(rightHeader) > rightHdrW) {
        rightHeader = utf8_safe_truncate(rightHeader, rightHdrW);
      }
      mvwprintw(helpWin, 3, hl.midCol + 2, "%s", rightHeader.c_str());
      wattroff(helpWin, COLOR_PAIR(18) | A_BOLD);

      int leftColW = std::max(1, hl.midCol - 3);
      int rightColW = std::max(1, (hl.w - 2) - (hl.midCol + 2));

      for (int i = 0; i < hl.displayRows; ++i) {
        size_t idx = (size_t)scrollOffset + i;
        int row = hl.firstItemRow + i;
        if (idx < leftItems.size()) {
          printKeyLine(row, 2, leftColW, leftItems[idx]);
        }
        if (idx < rightItems.size()) {
          printKeyLine(row, hl.midCol + 2, rightColW, rightItems[idx]);
        }
      }
    } else {
      // Single-column responsive layout for compact & narrow terminals
      wattron(helpWin, COLOR_PAIR(6) | A_BOLD);
      drawHLineWithJunction(2, "├", 0, "", "┤");
      drawHLineWithJunction(4, "├", 0, "", "┤");
      if (hl.footerDividerRow > 0) {
        drawHLineWithJunction(hl.footerDividerRow, "├", 0, "", "┤");
      }
      wattroff(helpWin, COLOR_PAIR(6) | A_BOLD);

      std::string hdr = (hl.w >= 40) ? "All Commands & Shortcuts" : "Shortcuts";
      int maxHdrW = std::max(1, hl.w - 4);
      if ((int)utf8_length(hdr) > maxHdrW)
        hdr = utf8_safe_truncate(hdr, maxHdrW);
      wattron(helpWin, COLOR_PAIR(18) | A_BOLD);
      mvwprintw(helpWin, 3, 2, "%s", hdr.c_str());
      wattroff(helpWin, COLOR_PAIR(18) | A_BOLD);

      int colW = std::max(1, hl.w - 4);
      for (int i = 0; i < hl.displayRows; ++i) {
        size_t idx = (size_t)scrollOffset + i;
        int row = hl.firstItemRow + i;
        if (idx < allItems.size()) {
          printKeyLine(row, 2, colW, allItems[idx]);
        }
      }
    }

    // Responsive Footer (row h - 2)
    int footerY = hl.h - 2;
    if (footerY > 1) {
      std::string closeHint = (hl.w >= 64) ? "[q / Esc / ?] Close" : "[q/Esc/?] Close";
      if (maxScroll > 0) {
        std::string rangeStr =
            std::to_string(scrollOffset + 1) + "-" +
            std::to_string(std::min(totalItems, (size_t)(scrollOffset + hl.displayRows))) + " of " +
            std::to_string(totalItems);
        std::string scrollInfo =
            (hl.w >= 68) ? ("[\u2191/\u2193/j/k] Scroll (" + rangeStr + ")")
                         : ("j/k " + rangeStr);
        int maxScrollW = std::max(1, hl.w - 4);
        if ((int)utf8_length(scrollInfo) > maxScrollW)
          scrollInfo = utf8_safe_truncate(scrollInfo, maxScrollW);

        wattron(helpWin, COLOR_PAIR(24) | A_BOLD);
        mvwprintw(helpWin, footerY, 2, "%s", scrollInfo.c_str());
        wattroff(helpWin, COLOR_PAIR(24) | A_BOLD);

        int scrollLen = (int)utf8_length(scrollInfo);
        int closeLen = (int)utf8_length(closeHint);
        if (hl.w >= scrollLen + closeLen + 6) {
          wattron(helpWin, A_DIM);
          mvwprintw(helpWin, footerY, hl.w - 2 - closeLen, "%s", closeHint.c_str());
          wattroff(helpWin, A_DIM);
        }
      } else {
        int closeLen = (int)utf8_length(closeHint);
        if (closeLen > hl.w - 4)
          closeHint = utf8_safe_truncate(closeHint, std::max(1, hl.w - 4));
        wattron(helpWin, A_DIM);
        mvwprintw(helpWin, footerY, 2, "%s", closeHint.c_str());
        wattroff(helpWin, A_DIM);
      }
    }

    touchwin(helpWin);
    wrefresh(helpWin);

    int ch = wgetch(helpWin);
    if (ch == 'q' || ch == 27 || ch == 10 || ch == ' ' || ch == '?') {
      break;
    } else if (ch == 'j' || ch == KEY_DOWN) {
      if (scrollOffset < maxScroll)
        scrollOffset++;
    } else if (ch == 'k' || ch == KEY_UP) {
      if (scrollOffset > 0)
        scrollOffset--;
    } else if (ch == KEY_NPAGE) {
      scrollOffset = std::min(maxScroll, scrollOffset + 5);
    } else if (ch == KEY_PPAGE) {
      scrollOffset = std::max(0, scrollOffset - 5);
    } else if (ch == 'g' || ch == KEY_HOME) {
      scrollOffset = 0;
    } else if (ch == 'G' || ch == KEY_END) {
      scrollOffset = maxScroll;
    } else if (ch == KEY_MOUSE) {
      MEVENT mevent;
      if (getmouse(&mevent) == OK) {
#if NCURSES_MOUSE_VERSION > 1
        if (mevent.bstate & BUTTON4_PRESSED) {
          if (scrollOffset > 0)
            scrollOffset = std::max(0, scrollOffset - 2);
        } else if (mevent.bstate & BUTTON5_PRESSED) {
          if (scrollOffset < maxScroll)
            scrollOffset = std::min(maxScroll, scrollOffset + 2);
        } else if (mevent.bstate &
                   (BUTTON1_CLICKED | BUTTON1_PRESSED | BUTTON3_CLICKED | BUTTON3_PRESSED)) {
          break;
        }
#else
        if (mevent.bstate & (BUTTON1_CLICKED | BUTTON1_PRESSED)) {
          break;
        }
#endif
      }
    } else if (ch == KEY_RESIZE) {
      delwin(helpWin);
      resize_term(0, 0);
      getmaxyx(stdscr, height, width);
      clearDirectRender();
      updateLayout();
      werase(stdscr);
      drawTabs();
      drawPinned();
      drawParent();
      drawCurrent();
      drawPreview();
      wnoutrefresh(stdscr);
      doupdate();

      hl = computeHelpLayout(width, height);
      helpWin = newwin(hl.h, hl.w, hl.startY, hl.startX);
      if (!helpWin) {
        timeout(50);
        return;
      }
      keypad(helpWin, TRUE);
      wtimeout(helpWin, -1);
      continue;
    } else {
      break;
    }
  }

  timeout(50);
  delwin(helpWin);
}

void FileManager::drawTasksOverlay() {
  clearDirectRender();
  int h = height - 4;
  int w = width - 8;
  if (h < 18)
    h = 18;
  if (w < 80)
    w = 80;
  if (h > height - 2)
    h = height - 2;
  if (w > width - 2)
    w = width - 2;

  int splitLine = h / 2 + 1;
  int startY = (height - h) / 2;
  int startX = (width - w) / 2;

  WINDOW* taskWin = newwin(h, w, startY, startX);
  if (!taskWin)
    return;

  keypad(taskWin, TRUE);
  wtimeout(taskWin, 200);

  size_t highlightedIndex = 0;

  while (true) {
    werase(taskWin);
    wattron(taskWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(taskWin);
    wattroff(taskWin, COLOR_PAIR(6) | A_BOLD);

    wattron(taskWin, COLOR_PAIR(1) | A_BOLD);
    std::string title = "󰙵 Active Tasks & Workers";
    if ((int)title.length() > w - 6) {
      title = utf8_safe_truncate(title, w - 6);
    }
    mvwprintw(taskWin, 1, 2, "%s", title.c_str());
    wattroff(taskWin, COLOR_PAIR(1) | A_BOLD);

    wattron(taskWin, COLOR_PAIR(6) | A_DIM);
    std::string separator = "";
    for (int k = 0; k < w - 2; ++k) {
      separator += "─";
    }
    mvwprintw(taskWin, 2, 1, "%s", separator.c_str());
    wattroff(taskWin, COLOR_PAIR(6) | A_DIM);

    std::vector<std::shared_ptr<AsyncTask>> tasksCopy;
    {
      std::lock_guard<std::mutex> lock(taskMutex);
      tasksCopy = activeTasks;
    }

    int maxDisplay = splitLine - 3;
    if (tasksCopy.empty()) {
      wattron(taskWin, A_DIM);
      mvwprintw(taskWin, 5, (w - 20) / 2, "No active background tasks");
      wattroff(taskWin, A_DIM);
      highlightedIndex = 0;
    } else {
      if (highlightedIndex >= tasksCopy.size()) {
        highlightedIndex = tasksCopy.empty() ? 0 : tasksCopy.size() - 1;
      }

      for (size_t i = 0; i < tasksCopy.size() && i < (size_t)maxDisplay; ++i) {
        const auto& task = tasksCopy[i];
        int y = 3 + i;
        bool isSelected = (i == highlightedIndex);

        if (isSelected) {
          wattron(taskWin, COLOR_PAIR(10) | A_BOLD);
          for (int x = 1; x < w - 1; ++x) {
            mvwaddch(taskWin, y, x, ' ');
          }
          wattron(taskWin, COLOR_PAIR(4) | A_BOLD);
          mvwprintw(taskWin, y, 1, "┃");
          wattroff(taskWin, COLOR_PAIR(4) | A_BOLD);

          wattron(taskWin, COLOR_PAIR(10) | A_BOLD);
          std::string typeText = task->type + (task->isPaused.load() ? " (Paused)" : "");
          mvwprintw(taskWin, y, 3, "[%d] %s", task->id, typeText.c_str());
        } else {
          std::string typeText = task->type + (task->isPaused.load() ? " (Paused)" : "");
          if (task->isPaused.load()) {
            wattron(taskWin, COLOR_PAIR(8) | A_BOLD);
          } else {
            wattron(taskWin, COLOR_PAIR(1) | A_BOLD);
          }
          mvwprintw(taskWin, y, 3, "[%d] %s", task->id, typeText.c_str());
          wattroff(taskWin, A_BOLD);
          if (task->isPaused.load()) {
            wattroff(taskWin, COLOR_PAIR(8));
          } else {
            wattroff(taskWin, COLOR_PAIR(1));
          }
        }

        int barW = 16;
        int prog = task->progress;
        if (prog < 0)
          prog = 0;
        if (prog > 100)
          prog = 100;
        std::string bar = "[";
        int filled = (prog * (barW - 2)) / 100;
        for (int b = 0; b < barW - 2; ++b) {
          if (b < filled)
            bar += "■";
          else
            bar += " ";
        }
        bar += "]";

        if (isSelected) {
          mvwprintw(taskWin, y, 14, "%s %3d%%", bar.c_str(), prog);
        } else {
          wattron(taskWin, COLOR_PAIR(7));
          mvwprintw(taskWin, y, 14, "%s %3d%%", bar.c_str(), prog);
          wattroff(taskWin, COLOR_PAIR(7));
        }

        std::string metrics = "";
        if (!task->isFinished.load()) {
          if (task->totalBytes > 0 && task->bytesProcessed.load() >= task->totalBytes) {
            metrics = "[Finalizing...]";
          } else {
            double elapsed =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - task->startTime)
                    .count();
            if (elapsed > 0.1) {
              std::stringstream ss;
              ss << std::fixed << std::setprecision(0) << elapsed << "s";
              metrics = "[" + ss.str() + "]";
              if ((task->type == "Copy" || task->type == "Move") &&
                  task->bytesProcessed.load() > 0) {
                double speed = (task->bytesProcessed.load() / (1024.0 * 1024.0)) / elapsed;
                std::stringstream ssSpeed;
                ssSpeed << std::fixed << std::setprecision(1) << speed << " MB/s";
                metrics += " (" + ssSpeed.str() + ")";

                if (task->totalBytes > task->bytesProcessed.load() && !task->isPaused.load()) {
                  uint64_t remainingBytes = task->totalBytes - task->bytesProcessed.load();
                  double speedBytesPerSec = task->bytesProcessed.load() / elapsed;
                  if (speedBytesPerSec > 1.0) {
                    double remainingSeconds = (double)remainingBytes / speedBytesPerSec;
                    auto formatETA = [](double remSec) -> std::string {
                      if (remSec < 0)
                        return "0s";
                      int total_secs = (int)remSec;
                      if (total_secs < 60)
                        return std::to_string(total_secs) + "s";
                      int mins = total_secs / 60;
                      int secs = total_secs % 60;
                      if (mins < 60)
                        return std::to_string(mins) + "m " + std::to_string(secs) + "s";
                      int hours = mins / 60;
                      mins = mins % 60;
                      return std::to_string(hours) + "h " + std::to_string(mins) + "m";
                    };
                    metrics += " ETA: " + formatETA(remainingSeconds);
                  }
                }
              }
            }
          }
        }

        std::string desc = task->description;
        int maxTotalW = w - 38;
        int metricsW = metrics.empty() ? 0 : (metrics.length() + 1);
        int maxDescW = maxTotalW - metricsW;
        if (maxDescW < 10)
          maxDescW = 10;

        if (desc.length() > (size_t)maxDescW) {
          int limit = maxDescW - 3;
          if (limit < 1)
            limit = 1;
          desc = utf8_safe_truncate(desc, limit) + "...";
        }

        if (!metrics.empty()) {
          desc += " " + metrics;
        }
        mvwprintw(taskWin, y, 36, "%s", desc.c_str());

        if (isSelected) {
          wattroff(taskWin, COLOR_PAIR(10) | A_BOLD);
        }
      }
    }

    // Draw Completed Tasks History Panel
    wattron(taskWin, COLOR_PAIR(6) | A_DIM);
    mvwprintw(taskWin, splitLine, 1, "%s", separator.c_str());
    wattroff(taskWin, COLOR_PAIR(6) | A_DIM);

    wattron(taskWin, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(taskWin, splitLine, 2, " Completed Tasks Log");
    wattroff(taskWin, COLOR_PAIR(1) | A_BOLD);

    int historyStartY = splitLine + 1;
    int historyMaxLines = h - 3 - historyStartY; // e.g. 18 - 3 - 11 = 4 lines
    std::vector<std::string> logsCopy;
    {
      std::lock_guard<std::mutex> lock(taskMutex);
      logsCopy = taskHistoryLogs;
    }

    if (logsCopy.empty()) {
      wattron(taskWin, A_DIM);
      mvwprintw(taskWin, historyStartY + 1, (w - 20) / 2, "No task logs recorded");
      wattroff(taskWin, A_DIM);
    } else {
      int logCount = logsCopy.size();
      int showCount = std::min(historyMaxLines, logCount);
      for (int i = 0; i < showCount; ++i) {
        std::string logLine = logsCopy[logCount - 1 - i]; // newest first
        if ((int)logLine.length() > w - 6) {
          logLine = utf8_safe_truncate(logLine, w - 6);
        }
        mvwprintw(taskWin, historyStartY + i, 2, "%s", logLine.c_str());
      }
    }

    std::string instr =
        "j/k: Navigate | Space/p: Pause/Resume | c: Clear logs | x/d: Kill | Esc: Close";
    if ((int)instr.length() > w - 4) {
      instr = "j/k: Nav | Space/p: Pause | c: Clr | x: Kill | Esc: Close";
    }
    wattron(taskWin, A_DIM);
    mvwprintw(taskWin, h - 2, 2, "%s", instr.c_str());
    wattroff(taskWin, A_DIM);

    wrefresh(taskWin);

    int ch = wgetch(taskWin);
    if (ch != ERR) {
      if (ch == 'c' || ch == 'C') {
        std::lock_guard<std::mutex> lock(taskMutex);
        for (auto& t : activeTasks) {
          if (t->isFinished.load() && t->workerThread.joinable()) {
            t->workerThread.join();
          }
        }
        activeTasks.erase(std::remove_if(activeTasks.begin(), activeTasks.end(),
                                         [](const std::shared_ptr<AsyncTask>& t) {
                                           return t->isFinished.load();
                                         }),
                          activeTasks.end());
        taskHistoryLogs.clear();
      } else if (ch == 'j' || ch == KEY_DOWN) {
        if (!tasksCopy.empty() && highlightedIndex < tasksCopy.size() - 1) {
          highlightedIndex++;
        }
      } else if (ch == 'k' || ch == KEY_UP) {
        if (highlightedIndex > 0) {
          highlightedIndex--;
        }
      } else if (ch == 'x' || ch == 'X' || ch == 'd' || ch == 'D') {
        if (!tasksCopy.empty() && highlightedIndex < tasksCopy.size()) {
          auto taskToCancel = tasksCopy[highlightedIndex];
          cancelTask(taskToCancel);
        }
      } else if (ch == ' ' || ch == 'p' || ch == 'P') {
        if (!tasksCopy.empty() && highlightedIndex < tasksCopy.size()) {
          auto taskToToggle = tasksCopy[highlightedIndex];
          toggleTaskPause(taskToToggle);
        }
      } else if (ch == 27 || ch == 'q' || ch == 'Q') {
        break;
      }
    }
  }

  timeout(50);
  delwin(taskWin);
  updateLayout();
}

