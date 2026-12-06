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

int FileManager::get_or_create_color_pair(short fg, short bg) {
  static std::map<std::pair<short, short>, int> pairCache;
  static int nextPairId = 110;

  auto key = std::make_pair(fg, bg);
  auto it = pairCache.find(key);
  if (it != pairCache.end()) {
    return it->second;
  }
  if (nextPairId < COLOR_PAIRS) {
    init_pair(nextPairId, fg, bg);
    pairCache[key] = nextPairId;
    return nextPairId++;
  } else if (COLOR_PAIRS > 110) {
    static int wrapPairId = 110;
    init_pair(wrapPairId, fg, bg);
    pairCache[key] = wrapPairId;
    int ret = wrapPairId++;
    if (wrapPairId >= COLOR_PAIRS)
      wrapPairId = 110;
    return ret;
  }
  return 0;
}

void FileManager::wprintw_ansi(WINDOW* win, int y, int x, const std::string& line, int maxW) {
  wmove(win, y, x);
  int startX = x;

  attr_t currentAttrs = A_NORMAL;
  short fg = -1;
  short bg = -1;

  size_t i = 0;
  while (i < line.size()) {
    int cx = getcurx(win);
    if (cx >= startX + maxW) {
      break;
    }

    if (line[i] == '\033' && i + 1 < line.size() && line[i + 1] == '[') {
      i += 2;
      std::string seq;
      while (i < line.size() && !isalpha(line[i])) {
        seq += line[i];
        i++;
      }
      if (i >= line.size())
        break;
      char cmd = line[i];
      i++;

      if (cmd == 'm') {
        std::vector<int> params;
        int val = 0;
        bool hasVal = false;
        for (char c : seq) {
          if (c == ';') {
            params.push_back(hasVal ? val : 0);
            val = 0;
            hasVal = false;
          } else if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            hasVal = true;
          }
        }
        if (hasVal) {
          params.push_back(val);
        }
        if (params.empty()) {
          params.push_back(0);
        }

        for (size_t p = 0; p < params.size(); ++p) {
          int valParam = params[p];
          if (valParam == 0) {
            currentAttrs = A_NORMAL;
            fg = -1;
            bg = -1;
          } else if (valParam == 1) {
            currentAttrs |= A_BOLD;
          } else if (valParam == 2) {
            currentAttrs |= A_DIM;
          } else if (valParam == 3) {
            currentAttrs |= A_ITALIC;
          } else if (valParam == 4) {
            currentAttrs |= A_UNDERLINE;
          } else if (valParam == 22) {
            currentAttrs &= ~A_BOLD;
            currentAttrs &= ~A_DIM;
          } else if (valParam == 23) {
            currentAttrs &= ~A_ITALIC;
          } else if (valParam == 24) {
            currentAttrs &= ~A_UNDERLINE;
          } else if (valParam >= 30 && valParam <= 37) {
            fg = valParam - 30;
          } else if (valParam == 39) {
            fg = -1;
          } else if (valParam >= 40 && valParam <= 47) {
            bg = valParam - 40;
          } else if (valParam == 49) {
            bg = -1;
          } else if (valParam >= 90 && valParam <= 97) {
            fg = valParam - 90 + 8;
          } else if (valParam >= 100 && valParam <= 107) {
            bg = valParam - 100 + 8;
          } else if (valParam == 38) {
            if (p + 2 < params.size() && params[p + 1] == 5) {
              fg = params[p + 2];
              p += 2;
            } else if (p + 4 < params.size() && params[p + 1] == 2) {
              int r = params[p + 2];
              int g = params[p + 3];
              int b = params[p + 4];
              if (r == g && g == b) {
                if (r < 8)
                  fg = 16;
                else if (r > 248)
                  fg = 231;
                else
                  fg = 232 + (r - 8) * 24 / 240;
              } else {
                int qr = (r * 5 + 127) / 255;
                int qg = (g * 5 + 127) / 255;
                int qb = (b * 5 + 127) / 255;
                fg = 16 + 36 * qr + 6 * qg + qb;
              }
              p += 4;
            }
          } else if (valParam == 48) {
            if (p + 2 < params.size() && params[p + 1] == 5) {
              bg = params[p + 2];
              p += 2;
            } else if (p + 4 < params.size() && params[p + 1] == 2) {
              int r = params[p + 2];
              int g = params[p + 3];
              int b = params[p + 4];
              if (r == g && g == b) {
                if (r < 8)
                  bg = 16;
                else if (r > 248)
                  bg = 231;
                else
                  bg = 232 + (r - 8) * 24 / 240;
              } else {
                int qr = (r * 5 + 127) / 255;
                int qg = (g * 5 + 127) / 255;
                int qb = (b * 5 + 127) / 255;
                bg = 16 + 36 * qr + 6 * qg + qb;
              }
              p += 4;
            }
          }
        }

        wattrset(win, currentAttrs);
        if (fg != -1 || bg != -1) {
          int pair = get_or_create_color_pair(fg, bg);
          wattron(win, COLOR_PAIR(pair));
        } else {
          wattron(win, COLOR_PAIR(2));
        }
      }
    } else {
      char c = line[i];
      if (c == '\r' || c == '\n') {
        i++;
        continue;
      }
      if (c == '\t') {
        int spacesToPrint = 4 - ((cx - startX) % 4);
        for (int s = 0; s < spacesToPrint; ++s) {
          cx = getcurx(win);
          if (cx >= startX + maxW)
            break;
          waddch(win, ' ');
        }
        i++;
      } else {
        size_t charLen = 1;
        unsigned char uc = (unsigned char)c;
        if ((uc & 0x80) != 0) {
          if ((uc & 0xE0) == 0xC0)
            charLen = 2;
          else if ((uc & 0xF0) == 0xE0)
            charLen = 3;
          else if ((uc & 0xF8) == 0xF0)
            charLen = 4;
        }
        if (charLen > 1 && i + charLen <= line.size()) {
          std::string mb = line.substr(i, charLen);
          waddstr(win, mb.c_str());
          i += charLen;
        } else {
          waddch(win, (unsigned char)c);
          i++;
        }
      }
    }
  }

  wattrset(win, A_NORMAL);
  wattron(win, COLOR_PAIR(2));
  int cx = getcurx(win);
  int prevCx = cx;
  while (cx < startX + maxW) {
    waddch(win, ' ');
    cx = getcurx(win);
    if (cx <= prevCx) {
      break;
    }
    prevCx = cx;
  }
}

void FileManager::clearDirectRender() {
  static bool inTmux = (std::getenv("TMUX") != nullptr);
  if (inTmux) {
    std::cout << "\033Ptmux;\033\033\033_Ga=d,d=A,q=2\033\033\\\033\\" << std::flush;
  } else {
    std::cout << "\033_Ga=d,d=A,q=2\033\\" << std::flush;
  }
  lastWasDirectRender = false;
  lastDrawnPath = "";
  lastDrawnGridKittyItems.clear();
}

int FileManager::getPreviewContentStartLine() {
  if (currentFiles.empty() || selectedIndex >= currentFiles.size()) {
    return 6;
  }
  if (isTrashMode) {
    return 8;
  }
  return currentFiles[selectedIndex].is_symlink ? 7 : 6;
}

void FileManager::sendKittyGraphics(const std::string& b64Data, int termY, int termX, int cols, int rows,
                       uint32_t imageId) {
  if (b64Data.empty() || cols <= 0 || rows <= 0)
    return;
  static bool inTmux = (std::getenv("TMUX") != nullptr);

  std::cout << "\033[" << termY << ";" << termX << "H";

  const size_t chunk_size = 2048;
  size_t total = b64Data.length();
  size_t offset = 0;
  while (offset < total) {
    size_t chunkLen = std::min(chunk_size, total - offset);
    bool isLast = (offset + chunkLen >= total);

    std::string cmd;
    if (offset == 0) {
      cmd = "\033_Ga=T,f=100,t=d,i=" + std::to_string(imageId) +
            ",q=2,C=1,c=" + std::to_string(cols) + ",r=" + std::to_string(rows) +
            ",m=" + (isLast ? "0" : "1") + ";" + b64Data.substr(offset, chunkLen) + "\033\\";
    } else {
      cmd = "\033_Gm=" + std::string(isLast ? "0" : "1") + ";" +
            b64Data.substr(offset, chunkLen) + "\033\\";
    }

    if (inTmux) {
      std::string wrapped = "\033Ptmux;\033";
      for (char c : cmd) {
        if (c == '\033')
          wrapped += "\033\033";
        else
          wrapped += c;
      }
      wrapped += "\033\\";
      std::cout << wrapped;
    } else {
      std::cout << cmd;
    }

    offset += chunkLen;
  }
}

void FileManager::drawGridKittyThumbnails() {
  if (visibleGridKittyItems.empty()) {
    if (lastWasDirectRender) {
      clearDirectRender();
    }
    return;
  }

  if (visibleGridKittyItems == lastDrawnGridKittyItems) {
    return;
  }

  clearDirectRender();

  for (const auto& item : visibleGridKittyItems) {
    if (item.b64.empty() || item.cols <= 0 || item.rows <= 0)
      continue;
    sendKittyGraphics(item.b64, item.termY, item.termX, item.cols, item.rows, item.imageId);
  }
  std::cout << std::flush;
  lastWasDirectRender = true;
  lastDrawnGridKittyItems = visibleGridKittyItems;
}

void FileManager::drawFromCache(PreviewType type) {
  std::lock_guard<std::mutex> lock(previewMutex);
  if (!winPreview)
    return;
  int pW, pH, pX, pY;
  getmaxyx(winPreview, pH, pW);
  getbegyx(winPreview, pY, pX);

  if (type == PreviewType::IMAGE && !cachedBase64.empty()) {
    int cols = (cachedImgW + 9) / 10;
    int rows = (cachedImgH + 19) / 20;

    int imgStartRow = getPreviewContentStartLine() + 1;
    int boxW = pW - 4;
    int boxH = pH - (imgStartRow + 1);

    if (boxW < 2 || boxH < 2)
      return;

    if (cols > boxW)
      cols = boxW;
    if (rows > boxH)
      rows = boxH;
    if (cols < 1)
      cols = 1;
    if (rows < 1)
      rows = 1;

    int offX = (boxW - cols) / 2;
    int offY = (boxH - rows) / 2;
    if (offX < 0)
      offX = 0;
    if (offY < 0)
      offY = 0;

    int termY = pY + imgStartRow + offY;
    int termX = pX + 3 + offX;
    sendKittyGraphics(cachedBase64, termY, termX, cols, rows, 1);
    std::cout << std::flush;
    lastWasDirectRender = true;
    lastDrawnPath = cachedPath;
  }
}

void FileManager::drawCachedTextPreview() {
  std::lock_guard<std::mutex> lock(previewMutex);
  if (cachedTextLines.empty())
    return;

  int maxW = getmaxx(winPreview) - 4;
  int startLine = getPreviewContentStartLine();
  int limit = getmaxy(winPreview) - startLine - 2;
  int totalLines = (int)cachedTextLines.size();
  previewTotalLines = totalLines;

  if (previewScrollOffset >= totalLines) {
    previewScrollOffset = std::max(0, totalLines - limit);
  }
  if (previewScrollOffset < 0) {
    previewScrollOffset = 0;
  }

  int lineLimit = std::min(totalLines - previewScrollOffset, limit);

  for (int i = 0; i < lineLimit; ++i) {
    wprintw_ansi(winPreview, startLine + i, 2, cachedTextLines[previewScrollOffset + i], maxW);
  }

  if (totalLines > limit) {
    wattron(winPreview, COLOR_PAIR(6) | A_DIM);
    int previewW = getmaxx(winPreview);
    std::string indicator = "[" + std::to_string(previewScrollOffset + 1) + "-" +
                            std::to_string(std::min(previewScrollOffset + limit, totalLines)) +
                            "/" + std::to_string(totalLines) + "]";
    if (previewW > (int)indicator.length() + 16) {
      mvwprintw(winPreview, 0, previewW - (int)indicator.length() - 2, "%s", indicator.c_str());
    }
    wattroff(winPreview, COLOR_PAIR(6) | A_DIM);
  }
}

void FileManager::drawStatusToast() {
  std::string msg;
  {
    std::lock_guard<std::mutex> lock(statusMutex);
    if (statusMessage.empty())
      return;

    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - statusTime).count() > 1800) {
      statusMessage = "";
      return;
    }
    msg = statusMessage;
  }

  int w = msg.length() + 4;
  if (w > width - 4) {
    w = width - 4;
  }
  if (w < 6) {
    w = 6;
  }
  int h = 3;
  int y = height - h - 1;
  if (y < 1) {
    y = 1;
  }
  int x = width - w - 2;
  if (x < 1) {
    x = 1;
  }

  WINDOW* toastWin = newwin(h, w, y, x);
  if (!toastWin)
    return;

  bool isError =
      msg.find("Failed") != std::string::npos || msg.find("Error") != std::string::npos;
  int colorPair = isError ? 8 : 7;

  wattron(toastWin, COLOR_PAIR(colorPair) | A_BOLD);
  drawRoundedBox(toastWin);
  wattroff(toastWin, COLOR_PAIR(colorPair) | A_BOLD);

  std::string dispMsg = msg;
  if ((int)dispMsg.length() > w - 4) {
    int limit = w - 7;
    if (limit < 1)
      limit = 1;
    dispMsg = utf8_safe_truncate(dispMsg, limit);
  }

  mvwprintw(toastWin, 1, 2, "%s", dispMsg.c_str());
  wnoutrefresh(toastWin);
  delwin(toastWin);
}

void FileManager::drawRoundedBox(WINDOW* win) {
  int my, mx;
  getmaxyx(win, my, mx);
  for (int i = 1; i < mx - 1; ++i) {
    mvwaddstr(win, 0, i, "─");
    mvwaddstr(win, my - 1, i, "─");
  }
  for (int i = 1; i < my - 1; ++i) {
    mvwaddstr(win, i, 0, "│");
    mvwaddstr(win, i, mx - 1, "│");
  }
  mvwaddstr(win, 0, 0, "╭");
  mvwaddstr(win, 0, mx - 1, "╮");
  mvwaddstr(win, my - 1, 0, "╰");
  mvwaddstr(win, my - 1, mx - 1, "╯");
}

void FileManager::drawPinned() {
  if (!winPinned)
    return;
  werase(winPinned);
  if (focusPinned)
    wattron(winPinned, COLOR_PAIR(18) | A_BOLD);
  else
    wattron(winPinned, COLOR_PAIR(15));
  drawRoundedBox(winPinned);
  wattroff(winPinned, COLOR_PAIR(18) | A_BOLD);
  wattroff(winPinned, COLOR_PAIR(15));

  wattron(winPinned, A_BOLD | COLOR_PAIR(4));
  mvwprintw(winPinned, 0, 2, " 󰐃 Pinned ");
  wattroff(winPinned, A_BOLD | COLOR_PAIR(4));

  for (size_t i = 0; i < pinnedPaths.size() && i < (size_t)getmaxy(winPinned) - 2; ++i) {
    wmove(winPinned, i + 1, 1);
    std::string name = pinnedPaths[i].filename().string();
    if (name.empty())
      name = pinnedPaths[i].string();
    int limit = getmaxx(winPinned) - 8;
    if (limit < 1)
      limit = 1;
    if (name.length() > (size_t)limit) {
      name = utf8_safe_truncate(name, limit);
    }

    if (focusPinned && i == pinnedIndex) {
      wattron(winPinned, COLOR_PAIR(10) | A_BOLD);
      for (int j = 0; j < getmaxx(winPinned) - 2; ++j)
        waddch(winPinned, ' ');
      wmove(winPinned, i + 1, 1);

      wattron(winPinned, COLOR_PAIR(4) | A_BOLD);
      waddstr(winPinned, "┃");
      wattroff(winPinned, COLOR_PAIR(4) | A_BOLD);

      wattron(winPinned, COLOR_PAIR(10) | A_BOLD);
      wprintw(winPinned, " %s %s", ICON_PIN, name.c_str());
      wattroff(winPinned, COLOR_PAIR(10) | A_BOLD);
    } else {
      wprintw(winPinned, "  %s %s", ICON_PIN, name.c_str());
    }
  }
  wnoutrefresh(winPinned);
}

void FileManager::drawParent() {
  if (!winParent)
    return;
  werase(winParent);
  if (parentFiles.empty()) {
    wnoutrefresh(winParent);
    return;
  }
  wattron(winParent, COLOR_PAIR(6));
  drawRoundedBox(winParent);
  wattroff(winParent, COLOR_PAIR(6));

  int maxLines = getmaxy(winParent) - 2;
  int highlightIdx = -1;
  for (size_t i = 0; i < parentFiles.size(); ++i)
    if (parentFiles[i].path == currentPath) {
      highlightIdx = i;
      break;
    }

  int start = 0;
  if (highlightIdx > maxLines / 2)
    start = highlightIdx - (maxLines / 2);
  if (start + maxLines > (int)parentFiles.size() && (int)parentFiles.size() > maxLines)
    start = parentFiles.size() - maxLines;

  for (int i = 0; i < maxLines && (start + i) < (int)parentFiles.size(); ++i) {
    const auto& file = parentFiles[start + i];
    bool isCurrent = (static_cast<int>(start + i) == highlightIdx);
    wmove(winParent, i + 1, 1);

    FileStyle style =
        getFileStyle(file.name, file.extension, file.is_directory, file.is_empty_directory);
    if (file.is_symlink) {
      style.icon = ICON_LINK;
    }
    int finalPair = getFinalPair(style.pair, false, isCurrent);

    std::string display = file.name;
    if (display.length() > (size_t)getmaxx(winParent) - 8) {
      int limit = getmaxx(winParent) - 11;
      if (limit < 1)
        limit = 1;
      display = utf8_safe_truncate(display, limit);
    }

    if (isCurrent) {
      wattron(winParent, COLOR_PAIR(finalPair) | A_BOLD);
      for (int j = 0; j < getmaxx(winParent) - 2; ++j)
        waddch(winParent, ' ');
      wmove(winParent, i + 1, 1);

      wattron(winParent, COLOR_PAIR(6) | A_BOLD);
      waddstr(winParent, "┃");
      wattroff(winParent, COLOR_PAIR(6) | A_BOLD);

      wattron(winParent, COLOR_PAIR(finalPair) | A_BOLD);
      wprintw(winParent, " %s %s", style.icon, display.c_str());
      wattroff(winParent, COLOR_PAIR(finalPair) | A_BOLD);
    } else {
      wattron(winParent, COLOR_PAIR(finalPair) | A_DIM);
      wprintw(winParent, "  %s %s", style.icon, display.c_str());
      wattroff(winParent, COLOR_PAIR(finalPair) | A_DIM);
    }
  }
  wnoutrefresh(winParent);
}

void FileManager::drawTabs() {
  move(0, 0);
  clrtoeol();

  if (tabs.empty())
    return;

  // Prepare tab displays and widths
  std::vector<std::string> tabDisplays;
  std::vector<int> tabWidths;
  for (size_t i = 0; i < tabs.size(); ++i) {
    std::string tabNumStr = (i == 9) ? "0" : std::to_string(i + 1);
    std::string tabName = tabs[i].currentPath.filename().string();
    if (tabName.empty()) {
      tabName = "/";
    }
    std::string disp = " " + tabNumStr + " " + tabName + " ";
    tabDisplays.push_back(disp);
    tabWidths.push_back(disp.length() + 4);
  }

  // Determine visible range [startTab, endTab] around activeTabIndex
  size_t startTab = 0;
  size_t endTab = tabs.size() - 1;

  while (true) {
    int totalWidth = 2;
    if (startTab > 0)
      totalWidth += 4;
    for (size_t i = startTab; i <= endTab; ++i) {
      totalWidth += tabWidths[i];
    }
    if (endTab < tabs.size() - 1)
      totalWidth += 4;

    if (totalWidth <= width || startTab == endTab) {
      break;
    }

    if (activeTabIndex - startTab > endTab - activeTabIndex) {
      startTab++;
    } else {
      endTab--;
    }
  }

  int x = 2;
  if (startTab > 0) {
    attron(COLOR_PAIR(6) | A_BOLD);
    mvprintw(0, x, "«");
    attroff(COLOR_PAIR(6) | A_BOLD);
    x += 3;
  }

  for (size_t i = startTab; i <= endTab && i < tabs.size(); ++i) {
    bool isActive = (i == activeTabIndex);
    bool isLeft = isDualPaneMode && (i == leftTabIndex);
    bool isRight = isDualPaneMode && (i == rightTabIndex);
    bool isPaneTab = isLeft || isRight;
    const std::string& disp = tabDisplays[i];

    if (isActive) {
      attron(COLOR_PAIR(6) | A_BOLD);
      mvprintw(0, x, "");
      attroff(COLOR_PAIR(6) | A_BOLD);

      attron(COLOR_PAIR(6) | A_BOLD | A_REVERSE);
      printw("%s", disp.c_str());
      attroff(COLOR_PAIR(6) | A_BOLD | A_REVERSE);

      attron(COLOR_PAIR(6) | A_BOLD);
      printw("");
      attroff(COLOR_PAIR(6) | A_BOLD);
    } else if (isPaneTab) {
      attron(COLOR_PAIR(6));
      mvprintw(0, x, "");
      attroff(COLOR_PAIR(6));

      attron(COLOR_PAIR(6) | A_BOLD);
      printw("%s", disp.c_str());
      attroff(COLOR_PAIR(6) | A_BOLD);

      attron(COLOR_PAIR(6));
      printw("");
      attroff(COLOR_PAIR(6));
    } else {
      attron(COLOR_PAIR(6) | A_DIM);
      mvprintw(0, x, "  %s  ", disp.c_str());
      attroff(COLOR_PAIR(6) | A_DIM);
    }
    x += tabWidths[i];
  }

  if (endTab < tabs.size() - 1) {
    attron(COLOR_PAIR(6) | A_BOLD);
    mvprintw(0, x, "»");
    attroff(COLOR_PAIR(6) | A_BOLD);
  }

  std::string viewBadge = (viewMode == ViewMode::VIEW_GRID) ? " [󰕰 Grid: V] " : " [󰈹 Columns: V] ";
  int badgeW = (int)viewBadge.length();
  if (width - badgeW - 2 > x + 2) {
    attron(COLOR_PAIR(viewMode == ViewMode::VIEW_GRID ? 5 : 6) | A_BOLD);
    mvprintw(0, width - badgeW - 2, "%s", viewBadge.c_str());
    attroff(COLOR_PAIR(viewMode == ViewMode::VIEW_GRID ? 5 : 6) | A_BOLD);
  }
}

void FileManager::drawPane(WINDOW* win, const fs::path& panePath, const std::vector<FileEntry>& paneFiles,
              size_t paneSelectedIndex, size_t& paneScrollOffset,
              const std::set<fs::path>& paneMultiSelection, bool paneIsSearching,
              bool paneIsTrashMode, bool hasFocus, bool paneIsDiskUsageMode) {
  werase(win);
  if (hasFocus)
    wattron(win, COLOR_PAIR(18) | A_BOLD);
  else
    wattron(win, COLOR_PAIR(6));
  drawRoundedBox(win);
  wattroff(win, A_BOLD);
  wattroff(win, COLOR_PAIR(18));
  wattroff(win, COLOR_PAIR(6));

  uintmax_t maxItemSize = 1;
  uintmax_t totalDirSize = 0;
  int pendingDirSizes = 0;
  if (paneIsDiskUsageMode) {
    for (const auto& f : paneFiles) {
      uintmax_t s = f.size;
      if (f.is_directory) {
        if (s == SIZE_CALCULATING) {
          std::lock_guard<std::mutex> cLock(cacheMutex);
          auto it = dirSizeCache.find(f.path.string());
          if (it != dirSizeCache.end()) {
            s = it->second;
          } else {
            pendingDirSizes++;
            s = 0;
          }
        }
      }
      totalDirSize += s;
      if (s > maxItemSize) {
        maxItemSize = s;
      }
    }
    if (totalDirSize == 0)
      totalDirSize = 1;
  }

  wattron(win, A_BOLD | COLOR_PAIR(1));
  if (paneIsSearching) {
    mvwprintw(win, 0, 2, "  Search Results ");
  } else if (paneIsTrashMode) {
    mvwprintw(win, 0, 2, " 󰩹 Trash ");
  } else if (paneIsDiskUsageMode) {
    std::string usageTitle = " 󰈐 Disk Usage: " + formatSize(totalDirSize);
    if (pendingDirSizes > 0) {
      usageTitle += " [scanning " + std::to_string(pendingDirSizes) + "...] ";
    } else {
      usageTitle += " (" + std::to_string(paneFiles.size()) + " items) ";
    }
    int maxTitleW = getmaxx(win) - 4;
    if (maxTitleW < 5)
      maxTitleW = 5;
    if ((int)usageTitle.length() > maxTitleW) {
      usageTitle = utf8_safe_truncate(usageTitle, maxTitleW - 3) + "... ";
    }
    wattron(win, A_BOLD | COLOR_PAIR(3));
    mvwprintw(win, 0, 2, "%s", usageTitle.c_str());
    wattroff(win, A_BOLD | COLOR_PAIR(3));
  } else {
    std::string title = " 󰉖 " + panePath.filename().string() + " ";
    int maxTitleW = getmaxx(win) - 4;
    if (maxTitleW < 5)
      maxTitleW = 5;
    if ((int)title.length() > maxTitleW) {
      std::string filename = panePath.filename().string();
      int maxFilenameW = maxTitleW - 6; // Subtracting " 󰉖 " and " "
      if (maxFilenameW < 3)
        maxFilenameW = 3;
      if ((int)filename.length() > maxFilenameW) {
        filename = utf8_safe_truncate(filename, maxFilenameW - 3) + "...";
      }
      title = " 󰉖 " + filename + " ";
    }
    mvwprintw(win, 0, 2, "%s", title.c_str());
  }
  wattroff(win, A_BOLD | COLOR_PAIR(1));

  if (paneIsSearching && paneFiles.empty()) {
    int my = getmaxy(win);
    int mx = getmaxx(win);
    wattron(win, COLOR_PAIR(7) | A_BOLD);
    mvwprintw(win, my / 2, (mx - 15) / 2, "  Searching... ");
    wattroff(win, COLOR_PAIR(7) | A_BOLD);
    wnoutrefresh(win);
    return;
  }

  if (!paneMultiSelection.empty()) {
    std::string selStr =
        " [ MULTI-SELECT: " + std::to_string(paneMultiSelection.size()) + " ITEMS ] ";
    wattron(win, COLOR_PAIR(9) | A_BOLD | A_REVERSE);
    mvwprintw(win, 0, getmaxx(win) - selStr.length() - 2, "%s", selStr.c_str());
    wattroff(win, COLOR_PAIR(9) | A_BOLD | A_REVERSE);
  }

  int maxLines = getmaxy(win) - 2;
  if (paneFiles.empty()) {
    wnoutrefresh(win);
    return;
  }

  size_t safeSelectedIndex = paneSelectedIndex;
  if (safeSelectedIndex >= paneFiles.size()) {
    safeSelectedIndex = paneFiles.size() - 1;
  }

  if (safeSelectedIndex < paneScrollOffset)
    paneScrollOffset = safeSelectedIndex;
  if (safeSelectedIndex >= paneScrollOffset + (size_t)maxLines)
    paneScrollOffset = safeSelectedIndex - maxLines + 1;

  for (int i = 0; i < maxLines && (paneScrollOffset + i) < paneFiles.size(); ++i) {
    int idx = paneScrollOffset + i;
    const auto& file = paneFiles[idx];
    wmove(win, i + 1, 1);

    bool isSelected = (hasFocus && idx == (int)safeSelectedIndex);
    bool isMultiSelected = paneMultiSelection.count(file.path);

    bool inClipboard = false;
    for (const auto& p : clipboard.paths) {
      if (p == file.path) {
        inClipboard = true;
        break;
      }
    }
    bool isDimmed = inClipboard && clipboard.isCut && !isSelected;

    FileStyle style =
        getFileStyle(file.name, file.extension, file.is_directory, file.is_empty_directory);
    if (file.is_symlink) {
      style.icon = ICON_LINK;
    }
    int finalPair = getFinalPair(style.pair, isSelected, false);

    if (isSelected) {
      wattron(win, COLOR_PAIR(finalPair) | A_BOLD);
      for (int j = 0; j < getmaxx(win) - 2; ++j)
        waddch(win, ' ');
      wmove(win, i + 1, 1);
    } else if (isMultiSelected) {
      wattron(win, COLOR_PAIR(9) | A_BOLD);
    } else {
      wattron(win, COLOR_PAIR(finalPair));
    }
    if (isDimmed) {
      wattron(win, A_DIM);
    }

    std::string dirPart = "";
    std::string filePart = file.name;
    if (paneIsSearching) {
      try {
        std::string relPath = fs::relative(file.path, panePath).string();
        size_t lastSlash = relPath.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
          dirPart = relPath.substr(0, lastSlash + 1);
          filePart = relPath.substr(lastSlash + 1);
        } else {
          filePart = relPath;
        }
      } catch (...) {
        filePart = file.name;
      }
    }

    std::string sz;
    uintmax_t curSize = file.size;
    bool isCalc = false;
    if (file.is_directory) {
      if (file.path.string().find("/gvfs/") != std::string::npos) {
        curSize = 0;
      } else if (curSize == SIZE_CALCULATING) {
        std::lock_guard<std::mutex> cLock(cacheMutex);
        auto it = dirSizeCache.find(file.path.string());
        if (it != dirSizeCache.end()) {
          curSize = it->second;
        } else {
          isCalc = true;
          curSize = 0;
        }
      }
    }

    if (paneIsDiskUsageMode || sortMode == SortMode::SIZE) {
      if (file.is_directory) {
        if (file.path.string().find("/gvfs/") != std::string::npos) {
          sz = "DIR";
        } else if (isCalc) {
          sz = "[calc...]";
        } else {
          sz = formatSize(curSize);
        }
      } else {
        sz = formatSize(curSize);
      }
    } else {
      sz = file.modified_time_str;
    }

    int rightBlockWidth = 0;
    int barWidth = 0;
    int filledBlocks = 0;
    double pct = 0.0;
    std::string pctStr = "";

    if (paneIsDiskUsageMode) {
      int winW = getmaxx(win);
      if (winW >= 68)
        barWidth = 12;
      else if (winW >= 54)
        barWidth = 8;
      else if (winW >= 44)
        barWidth = 5;
      else
        barWidth = 0;

      if (totalDirSize > 0 && curSize > 0 && !isCalc) {
        pct = ((double)curSize / (double)totalDirSize) * 100.0;
      }
      char pctBuf[16];
      if (isCalc) {
        snprintf(pctBuf, sizeof(pctBuf), "  ... ");
      } else {
        snprintf(pctBuf, sizeof(pctBuf), "%5.1f%%", pct);
      }
      pctStr = pctBuf;

      if (barWidth > 0) {
        if (maxItemSize > 0 && curSize > 0 && !isCalc) {
          double ratio = (double)curSize / (double)maxItemSize;
          filledBlocks = (int)(ratio * barWidth + 0.5);
          if (filledBlocks > barWidth)
            filledBlocks = barWidth;
          if (filledBlocks == 0 && curSize > 0)
            filledBlocks = 1;
        } else {
          filledBlocks = 0;
        }
        rightBlockWidth = (barWidth + 2) + 1 + 6 + 1 + std::max((int)sz.length(), 8);
      } else {
        rightBlockWidth = 6 + 1 + std::max((int)sz.length(), 8);
      }
    } else {
      rightBlockWidth = (int)sz.length();
    }

    int availWidth = getmaxx(win) - rightBlockWidth - 11;
    if (availWidth < 10)
      availWidth = 10;

    std::string fullDisplay = dirPart + filePart;
    std::string symDisplay = "";
    if (file.is_symlink) {
      symDisplay = " 󰌹 " + file.symlink_target;
    }

    std::string totalDisplay = fullDisplay + symDisplay;
    size_t totalLen = utf8_length(totalDisplay);
    if (totalLen > (size_t)availWidth) {
      size_t fullLen = utf8_length(fullDisplay);
      if (fullLen >= (size_t)availWidth) {
        int limit = (int)availWidth - 3;
        if (limit < 1)
          limit = 1;
        fullDisplay = utf8_safe_truncate(fullDisplay, limit);
        size_t lastSlash = fullDisplay.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
          dirPart = fullDisplay.substr(0, lastSlash + 1);
          filePart = fullDisplay.substr(lastSlash + 1);
        } else {
          dirPart = "";
          filePart = fullDisplay;
        }
        symDisplay = "";
      } else {
        size_t maxSymLen = availWidth - fullLen;
        if (maxSymLen >= 7) {
          std::string symTarget = file.symlink_target;
          int limit = (int)maxSymLen - 3;
          if (limit < 1)
            limit = 1;
          symTarget = utf8_safe_truncate(symTarget, limit);
          symDisplay = " 󰌹 " + symTarget;
        } else {
          symDisplay = "";
        }
      }
    }

    std::string marker = " ";
    if (isMultiSelected) {
      marker = (ICON_SELECTED && strlen(ICON_SELECTED) > 0) ? ICON_SELECTED : "✓";
    } else if (inClipboard) {
      marker = clipboard.isCut ? "󰆐" : "󰆏";
    }

    if (isSelected) {
      wattron(win, COLOR_PAIR(6) | A_BOLD);
      waddstr(win, "┃");
      wattroff(win, COLOR_PAIR(6) | A_BOLD);

      if (isMultiSelected) {
        wattron(win, COLOR_PAIR(9) | A_BOLD);
        wprintw(win, "%s ", marker.c_str());
        wattroff(win, COLOR_PAIR(9) | A_BOLD);
      } else if (inClipboard) {
        int clipPair = clipboard.isCut ? 8 : 28;
        wattron(win, COLOR_PAIR(clipPair) | A_BOLD);
        wprintw(win, "%s ", marker.c_str());
        wattroff(win, COLOR_PAIR(clipPair) | A_BOLD);
      } else {
        waddstr(win, "  ");
      }

      wattron(win, COLOR_PAIR(finalPair) | A_BOLD);
      wprintw(win, "%s ", style.icon);
    } else {
      if (isMultiSelected) {
        wattron(win, COLOR_PAIR(9) | A_BOLD);
        wprintw(win, " %s ", marker.c_str());
        wattroff(win, COLOR_PAIR(9) | A_BOLD);
      } else if (inClipboard) {
        int clipPair = clipboard.isCut ? 8 : 28;
        wattron(win, COLOR_PAIR(clipPair) | A_BOLD);
        wprintw(win, " %s ", marker.c_str());
        wattroff(win, COLOR_PAIR(clipPair) | A_BOLD);
      } else {
        waddstr(win, "   ");
      }

      int iconPair = isMultiSelected ? 9 : style.pair;
      wattron(win, COLOR_PAIR(iconPair) | (isMultiSelected ? A_BOLD : A_NORMAL));
      wprintw(win, "%s ", style.icon);
      wattroff(win, COLOR_PAIR(iconPair) | (isMultiSelected ? A_BOLD : A_NORMAL));
    }

    if (paneIsSearching && !dirPart.empty()) {
      if (isSelected) {
        wprintw(win, "%s%s", dirPart.c_str(), filePart.c_str());
      } else {
        wattron(win, A_DIM);
        wprintw(win, "%s", dirPart.c_str());
        wattroff(win, A_DIM);
        if (isMultiSelected)
          wattron(win, COLOR_PAIR(9) | A_BOLD);
        wprintw(win, "%s", filePart.c_str());
        if (isMultiSelected)
          wattroff(win, COLOR_PAIR(9) | A_BOLD);
      }
    } else {
      if (isSelected) {
        wprintw(win, "%s", filePart.c_str());
      } else {
        if (isMultiSelected)
          wattron(win, COLOR_PAIR(9) | A_BOLD);
        wprintw(win, "%s", filePart.c_str());
        if (isMultiSelected)
          wattroff(win, COLOR_PAIR(9) | A_BOLD);
      }
    }

    if (!symDisplay.empty()) {
      bool targetDimmed = !isSelected;
      if (targetDimmed) {
        wattron(win, A_DIM);
      }
      wprintw(win, "%s", symDisplay.c_str());
      if (targetDimmed) {
        wattroff(win, A_DIM);
      }
    }

    // Explicitly clear the gap between filename/symlink and the date/size string
    int dateStart = getmaxx(win) - rightBlockWidth - 2;
    int curY, curX;
    getyx(win, curY, curX);
    for (int k = curX; k < dateStart; ++k) {
      waddch(win, ' ');
    }
    wmove(win, curY, dateStart);

    if (paneIsDiskUsageMode) {
      if (barWidth > 0) {
        if (!isSelected)
          wattron(win, A_DIM);
        waddstr(win, "[");
        if (!isSelected)
          wattroff(win, A_DIM);

        int barPair = 6;
        if (pct >= 50.0)
          barPair = 3;
        else if (pct >= 20.0)
          barPair = 18;
        else if (pct >= 5.0)
          barPair = 6;

        if (!isSelected) {
          wattron(win, COLOR_PAIR(barPair) | (pct >= 20.0 ? A_BOLD : A_NORMAL));
        }
        for (int b = 0; b < filledBlocks; ++b) {
          waddstr(win, "█");
        }
        if (!isSelected) {
          wattroff(win, COLOR_PAIR(barPair) | (pct >= 20.0 ? A_BOLD : A_NORMAL));
        }

        if (!isSelected)
          wattron(win, A_DIM);
        for (int b = filledBlocks; b < barWidth; ++b) {
          waddstr(win, "░");
        }
        waddstr(win, "] ");
        if (!isSelected)
          wattroff(win, A_DIM);
      }

      if (!isSelected) {
        int pctPair = (pct >= 50.0) ? 3 : (pct >= 20.0 ? 18 : 6);
        wattron(win, COLOR_PAIR(pctPair) | (pct >= 20.0 ? A_BOLD : A_NORMAL));
      }
      wprintw(win, "%s ", pctStr.c_str());
      if (!isSelected) {
        wattroff(win, COLOR_PAIR(3) | COLOR_PAIR(18) | COLOR_PAIR(6) | A_BOLD);
      }

      int pad = 8 - (int)sz.length();
      for (int p = 0; p < pad; ++p)
        waddch(win, ' ');
      if (!isSelected && isCalc) {
        wattron(win, A_DIM);
      }
      wprintw(win, "%s", sz.c_str());
      if (!isSelected && isCalc) {
        wattroff(win, A_DIM);
      }
    } else {
      wprintw(win, "%s", sz.c_str());
    }

    if (isDimmed) {
      wattron(win, A_DIM);
    }
    if (isSelected) {
      wattroff(win, COLOR_PAIR(finalPair) | A_BOLD);
    } else if (isMultiSelected)
      wattroff(win, COLOR_PAIR(9) | A_BOLD);
    else
      wattroff(win, COLOR_PAIR(finalPair));
    if (isDimmed) {
      wattroff(win, A_DIM);
    }
  }

  // Redraw the borders at the very end of rendering to ensure they are never broken by text
  // drawing
  if (hasFocus)
    wattron(win, COLOR_PAIR(6) | A_BOLD);
  else
    wattron(win, COLOR_PAIR(6));
  drawRoundedBox(win);
  wattroff(win, A_BOLD);
  wattroff(win, COLOR_PAIR(6));

  wnoutrefresh(win);
}

void FileManager::drawGridPane(WINDOW* win, const fs::path& panePath, const std::vector<FileEntry>& paneFiles,
                  size_t paneSelectedIndex, size_t& paneGridScrollRow,
                  const std::set<fs::path>& paneMultiSelection, bool paneIsSearching,
                  bool paneIsTrashMode, bool hasFocus, bool paneIsDiskUsageMode) {
  if (!win)
    return;
  visibleGridKittyItems.clear();
  werase(win);
  if (hasFocus)
    wattron(win, COLOR_PAIR(18) | A_BOLD);
  else
    wattron(win, COLOR_PAIR(6));
  drawRoundedBox(win);
  wattroff(win, A_BOLD | COLOR_PAIR(18) | COLOR_PAIR(6));

  // Title rendering on top border
  wattron(win, A_BOLD | COLOR_PAIR(1));
  if (paneIsSearching) {
    mvwprintw(win, 0, 2, "  Search Results [GRID] ");
  } else if (paneIsTrashMode) {
    mvwprintw(win, 0, 2, " 󰩹 Trash [GRID] ");
  } else if (paneIsDiskUsageMode) {
    std::string usageTitle = " 󰈐 Disk Usage [GRID] ";
    mvwprintw(win, 0, 2, "%s", usageTitle.c_str());
  } else {
    std::string title = " 󰉖 " + panePath.filename().string() + " ";
    int maxTitleW = getmaxx(win) - 4;
    if (maxTitleW < 5) maxTitleW = 5;
    if ((int)title.length() > maxTitleW) {
      std::string filename = panePath.filename().string();
      int maxFilenameW = maxTitleW - 6;
      if (maxFilenameW < 3) maxFilenameW = 3;
      if ((int)filename.length() > maxFilenameW) {
        filename = utf8_safe_truncate(filename, maxFilenameW - 3) + "...";
      }
      title = " 󰉖 " + filename + " ";
    }
    mvwprintw(win, 0, 2, "%s", title.c_str());
  }
  wattroff(win, A_BOLD | COLOR_PAIR(1));

  // Multi-selection badge and view badge on top border right
  if (!paneMultiSelection.empty()) {
    std::string rightBadge = " [ MULTI-SELECT: " + std::to_string(paneMultiSelection.size()) + " ] ";
    wattron(win, COLOR_PAIR(9) | A_BOLD | A_REVERSE);
    mvwprintw(win, 0, getmaxx(win) - rightBadge.length() - 2, "%s", rightBadge.c_str());
    wattroff(win, COLOR_PAIR(9) | A_BOLD | A_REVERSE);
  } else {
    std::string gridBadge = " [2D GRID] ";
    if (getmaxx(win) > (int)gridBadge.length() + 15) {
      wattron(win, COLOR_PAIR(6) | A_DIM);
      mvwprintw(win, 0, getmaxx(win) - gridBadge.length() - 2, "%s", gridBadge.c_str());
      wattroff(win, COLOR_PAIR(6) | A_DIM);
    }
  }

  int my = getmaxy(win);
  int mx = getmaxx(win);
  int usableH = my - 2;
  int usableW = mx - 2;
  if (usableH <= 0 || usableW <= 0) {
    wnoutrefresh(win);
    return;
  }

  if (paneFiles.empty()) {
    if (paneIsSearching) {
      wattron(win, COLOR_PAIR(7) | A_BOLD);
      mvwprintw(win, my / 2, std::max(1, (mx - 15) / 2), "  Searching... ");
      wattroff(win, COLOR_PAIR(7) | A_BOLD);
    } else {
      wattron(win, COLOR_PAIR(6) | A_DIM);
      mvwprintw(win, my / 2, std::max(1, (mx - 18) / 2), " 󰉖 Empty Directory ");
      wattroff(win, COLOR_PAIR(6) | A_DIM);
    }
    wnoutrefresh(win);
    return;
  }

  GridLayout gl = computeGridLayout(mx, my);
  int cardW = gl.cardW;
  int gapX = gl.gapX;
  int cardH = gl.cardH;
  int gapY = gl.gapY;
  int numCols = gl.numCols;
  int startX = gl.startX;
  int visibleRows = gl.visibleRows;
  bool showInspector = gl.showInspector;
  int inspH = gl.inspH;
  int startY = gl.startY;

  size_t safeSelectedIndex = paneSelectedIndex;
  if (safeSelectedIndex >= paneFiles.size()) {
    safeSelectedIndex = paneFiles.size() - 1;
  }

  size_t selectedRow = safeSelectedIndex / numCols;
  if (selectedRow < paneGridScrollRow) {
    paneGridScrollRow = selectedRow;
  }
  if (selectedRow >= paneGridScrollRow + visibleRows) {
    paneGridScrollRow = selectedRow - visibleRows + 1;
  }

  // Scroll indicators on window borders
  if (paneGridScrollRow > 0) {
    wattron(win, COLOR_PAIR(18) | A_BOLD);
    mvwprintw(win, 0, (mx - 7) / 2, " ▲ ▲ ▲ ");
    wattroff(win, COLOR_PAIR(18) | A_BOLD);
  }
  if ((paneGridScrollRow + visibleRows) * numCols < paneFiles.size()) {
    if (!showInspector) {
      wattron(win, COLOR_PAIR(18) | A_BOLD);
      mvwprintw(win, my - 1, (mx - 7) / 2, " ▼ ▼ ▼ ");
      wattroff(win, COLOR_PAIR(18) | A_BOLD);
    }
  }

  for (int r = 0; r < visibleRows; ++r) {
    size_t fileRow = paneGridScrollRow + r;
    for (int c = 0; c < numCols; ++c) {
      size_t fileIdx = fileRow * numCols + c;
      if (fileIdx >= paneFiles.size())
        break;
      const auto& file = paneFiles[fileIdx];
      int cx = startX + c * (cardW + gapX);
      int cy = startY + r * (cardH + gapY);

      if (cy + cardH > my - 1 - inspH)
        break;

      bool isSelected = (hasFocus && fileIdx == safeSelectedIndex);
      bool isMultiSelected = paneMultiSelection.count(file.path);

      bool inClipboard = false;
      for (const auto& p : clipboard.paths) {
        if (p == file.path) {
          inClipboard = true;
          break;
        }
      }
      bool isDimmed = inClipboard && clipboard.isCut && !isSelected;

      FileStyle style = getFileStyle(file.name, file.extension, file.is_directory, file.is_empty_directory);
      if (file.is_symlink) {
        style.icon = ICON_LINK;
      }
      int finalPair = getFinalPair(style.pair, false, false);
      int selPair = getFinalPair(style.pair, true, false);

      int borderPair = 15;
      if (isSelected) {
        borderPair = 18;
      } else if (isMultiSelected) {
        borderPair = 9;
      }

      int borderAttr = COLOR_PAIR(borderPair);
      if (isSelected || isMultiSelected) {
        borderAttr |= A_BOLD;
      }
      if (isDimmed) {
        borderAttr |= A_DIM;
      }

      std::string extLower = file.extension;
      std::transform(extLower.begin(), extLower.end(), extLower.begin(), ::tolower);
      bool isImg = (IMAGE_EXTS.count(extLower) > 0);
      bool isVid = (VIDEO_EXTS.count(extLower) > 0);
      bool isMedia = (isImg || isVid);
      int innerW = cardW - 2;
      int thumbW = 14;
      int thumbH = 4;
      bool canShowThumb = configGridThumbnails && (innerW >= thumbW);
      bool hasThumbnail = false;
      std::string thumbB64;
      std::vector<std::string> thumbLines;

      if (isMedia && canShowThumb) {
        std::string fPath = file.path.string();
        std::lock_guard<std::mutex> tLock(gridThumbnailMutex);
        auto it = gridThumbnailMap.find(fPath);
        if (it != gridThumbnailMap.end()) {
          if (it->second.isReady) {
            hasThumbnail = true;
            thumbB64 = it->second.b64Data;
            thumbLines = it->second.lines;
          }
        } else {
          if (gridThumbnailPending.find(fPath) == gridThumbnailPending.end()) {
            gridThumbnailPending.insert(fPath);
            gridThumbnailQueue.push_back(fPath);
            gridThumbnailCv.notify_one();
          }
        }
      }

      // Row 0: Top card border
      wattron(win, borderAttr);
      if (isSelected) {
        mvwprintw(win, cy, cx, "╔");
        for (int b = 1; b < cardW - 1; ++b) {
          wprintw(win, "═");
        }
        wprintw(win, "╗");
      } else {
        mvwprintw(win, cy, cx, "╭");
        for (int b = 1; b < cardW - 1; ++b) {
          wprintw(win, "─");
        }
        wprintw(win, "╮");
      }
      wattroff(win, borderAttr);

      if (isVid && cardW >= 8) {
        wattron(win, COLOR_PAIR(style.pair) | A_BOLD);
        mvwprintw(win, cy, cx + 2, "");
        wattroff(win, COLOR_PAIR(style.pair) | A_BOLD);
      }

      if (isSelected && cardW >= 8) {
        int diamondX = cx + cardW / 2;
        if (isVid && diamondX <= cx + 3) {
          diamondX = cx + 5;
        }
        if (!isMultiSelected || diamondX < cx + cardW - 6) {
          wattron(win, COLOR_PAIR(18) | A_BOLD);
          mvwprintw(win, cy, diamondX, "◆");
          wattroff(win, COLOR_PAIR(18) | A_BOLD);
        }
      }

      if (isMultiSelected && cardW >= 8) {
        wattron(win, COLOR_PAIR(9) | A_BOLD);
        mvwprintw(win, cy, cx + cardW - 5, "[✔]");
        wattroff(win, COLOR_PAIR(9) | A_BOLD);
      }

      // Rows 1-4: Left & Right border + inner space clearing
      int innerPair = (isSelected && !hasThumbnail) ? selPair : 0;
      int innerAttr = innerPair ? COLOR_PAIR(innerPair) : 0;

      for (int cr = 1; cr <= 4; ++cr) {
        wattron(win, borderAttr);
        mvwprintw(win, cy + cr, cx, "%s", isSelected ? "║" : "│");
        mvwprintw(win, cy + cr, cx + cardW - 1, "%s", isSelected ? "║" : "│");
        wattroff(win, borderAttr);

        if (innerAttr) wattron(win, innerAttr);
        for (int s = 0; s < innerW; ++s) {
          mvwaddch(win, cy + cr, cx + 1 + s, ' ');
        }
        if (innerAttr) wattroff(win, innerAttr);
      }

      if (hasThumbnail) {
        int thumbX = cx + 1 + (innerW > thumbW ? (innerW - thumbW) / 2 : 0);
        if (!thumbB64.empty()) {
          int winY, winX;
          getbegyx(win, winY, winX);
          int termY = winY + cy + 1 + 1; // 1-indexed for terminal (Row 1 of card)
          int termX = winX + thumbX + 1; // 1-indexed for terminal
          uint32_t imgId = 100 + (uint32_t)visibleGridKittyItems.size();
          visibleGridKittyItems.push_back({thumbB64, termY, termX, thumbW, thumbH, imgId});
        } else {
          for (size_t l = 0; l < thumbLines.size() && (int)l < thumbH; ++l) {
            wprintw_ansi(win, cy + 1 + (int)l, thumbX, thumbLines[l], thumbW);
          }
        }
      } else {
        // Row 2: Icon line (centered)
        size_t iconLen = utf8_length(style.icon);
        int iconX = cx + 1 + (innerW > (int)iconLen ? (innerW - (int)iconLen) / 2 : 0);
        int iconPair = isSelected ? selPair : style.pair;
        wattron(win, COLOR_PAIR(iconPair) | A_BOLD);
        if (isDimmed) wattron(win, A_DIM);
        mvwprintw(win, cy + 2, iconX, "%s", style.icon);
        wattroff(win, COLOR_PAIR(iconPair) | A_BOLD);
        if (isDimmed) wattroff(win, A_DIM);

        // Row 3: Secondary info line (centered)
        std::string infoStr;
        if (file.is_directory) {
          if (file.is_empty_directory) {
            infoStr = "empty";
          } else {
            uintmax_t dsz = file.size;
            if (dsz == SIZE_CALCULATING) {
              std::lock_guard<std::mutex> cLock(cacheMutex);
              auto it = dirSizeCache.find(file.path.string());
              if (it != dirSizeCache.end()) dsz = it->second;
            }
            if (dsz != SIZE_CALCULATING && dsz > 0) {
              infoStr = formatSize(dsz);
            } else {
              infoStr = "folder";
            }
          }
        } else {
          infoStr = formatSize(file.size);
        }
        std::string dispInfo = utf8_safe_truncate(infoStr, innerW);
        int infoX = cx + 1 + (innerW > (int)utf8_length(dispInfo) ? (innerW - (int)utf8_length(dispInfo)) / 2 : 0);
        int infoPair = isSelected ? selPair : 2;
        wattron(win, COLOR_PAIR(infoPair) | (isSelected ? A_BOLD : A_DIM));
        mvwprintw(win, cy + 3, infoX, "%s", dispInfo.c_str());
        wattroff(win, COLOR_PAIR(infoPair) | (isSelected ? A_BOLD : A_DIM));
      }

      // Row 5: Filename line
      wattron(win, borderAttr);
      mvwprintw(win, cy + 5, cx, "%s", isSelected ? "║" : "│");
      mvwprintw(win, cy + 5, cx + cardW - 1, "%s", isSelected ? "║" : "│");
      wattroff(win, borderAttr);

      int namePair = isSelected ? selPair : finalPair;
      int nameAttr = COLOR_PAIR(namePair) | (isSelected ? A_BOLD : 0);

      wattron(win, nameAttr);
      for (int s = 0; s < innerW; ++s) {
        mvwaddch(win, cy + 5, cx + 1 + s, ' ');
      }
      std::string dispName = utf8_safe_truncate_middle(file.name, innerW);
      std::string selDisp = dispName;
      if (isSelected && (int)utf8_length(dispName) + 4 <= innerW) {
        selDisp = "▸ " + dispName + " ◂";
      } else if (isSelected && (int)utf8_length(dispName) + 2 <= innerW) {
        selDisp = "▸" + dispName + "◂";
      }
      int nameX = cx + 1 + (innerW > (int)utf8_length(selDisp) ? (innerW - (int)utf8_length(selDisp)) / 2 : 0);
      if (isDimmed) wattron(win, A_DIM);
      mvwprintw(win, cy + 5, nameX, "%s", selDisp.c_str());
      if (isDimmed) wattroff(win, A_DIM);
      wattroff(win, nameAttr);

      // Row 6: Bottom card border
      wattron(win, borderAttr);
      if (isSelected) {
        mvwprintw(win, cy + 6, cx, "╚");
        for (int b = 1; b < cardW - 1; ++b) {
          wprintw(win, "═");
        }
        wprintw(win, "╝");
      } else {
        mvwprintw(win, cy + 6, cx, "╰");
        for (int b = 1; b < cardW - 1; ++b) {
          wprintw(win, "─");
        }
        wprintw(win, "╯");
      }
      wattroff(win, borderAttr);
    }
  }

  // If directory has few items leaving empty space above the inspector,
  // render a subtle, elegant Directory Overview Watermark in the middle space
  size_t fileRows = (paneFiles.size() + numCols - 1) / numCols;
  if (paneGridScrollRow == 0 && fileRows < (size_t)visibleRows && showInspector) {
    int inspY = my - 1 - inspH;
    int lastCardBottomY = startY + (int)fileRows * (cardH + gapY) - gapY;
    int emptyGap = inspY - lastCardBottomY;
    if (emptyGap >= 5) {
      uintmax_t totalDirSize = 0;
      int folderCount = 0;
      int docCount = 0;
      int mediaCount = 0;
      int codeCount = 0;

      for (const auto& fe : paneFiles) {
        if (fe.is_directory) {
          folderCount++;
        } else {
          totalDirSize += fe.size;
          std::string ext = fe.extension;
          std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
          if (IMAGE_EXTS.count(ext) || VIDEO_EXTS.count(ext) || AUDIO_EXTS.count(ext)) {
            mediaCount++;
          } else if (ext == ".pdf" || ext == ".doc" || ext == ".docx" || ext == ".md" || ext == ".txt") {
            docCount++;
          } else if (ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".h" || ext == ".hpp" ||
                     ext == ".py" || ext == ".rs" || ext == ".go" || ext == ".js" || ext == ".ts") {
            codeCount++;
          }
        }
      }

      std::string dName = panePath.filename().string();
      if (dName.empty()) dName = "Directory";
      std::string statLine1 = "󰉖  " + dName + "  •  " + std::to_string(paneFiles.size()) + " items";
      if (totalDirSize > 0) {
        statLine1 += "  •  " + formatSize(totalDirSize);
      }

      std::vector<std::string> parts;
      if (folderCount > 0) parts.push_back(std::to_string(folderCount) + " folder" + (folderCount == 1 ? "" : "s"));
      if (mediaCount > 0) parts.push_back(std::to_string(mediaCount) + " media");
      if (docCount > 0) parts.push_back(std::to_string(docCount) + " document" + (docCount == 1 ? "" : "s"));
      if (codeCount > 0) parts.push_back(std::to_string(codeCount) + " code file" + (codeCount == 1 ? "" : "s"));

      std::string statLine2 = "";
      for (size_t pi = 0; pi < parts.size(); ++pi) {
        if (pi > 0) statLine2 += "  •  ";
        statLine2 += parts[pi];
      }

      int midY = lastCardBottomY + emptyGap / 2;
      int l1X = std::max(2, (mx - (int)utf8_length(statLine1)) / 2);
      wattron(win, COLOR_PAIR(6) | A_DIM);
      mvwprintw(win, midY - (statLine2.empty() ? 0 : 1), l1X, "%s", statLine1.c_str());
      if (!statLine2.empty()) {
        int l2X = std::max(2, (mx - (int)utf8_length(statLine2)) / 2);
        mvwprintw(win, midY + 1, l2X, "%s", statLine2.c_str());
      }
      wattroff(win, COLOR_PAIR(6) | A_DIM);
    }
  }

  // Redraw window border at the end
  if (hasFocus)
    wattron(win, COLOR_PAIR(18) | A_BOLD);
  else
    wattron(win, COLOR_PAIR(6));
  drawRoundedBox(win);
  wattroff(win, A_BOLD | COLOR_PAIR(18) | COLOR_PAIR(6));

  // Media & File Details Inspector Footer Bar
  if (showInspector && inspH >= 2 && !paneFiles.empty()) {
    int inspY = my - 1 - inspH;

    int borderPair = hasFocus ? 18 : 6;
    int borderAttr = COLOR_PAIR(borderPair) | (hasFocus ? A_BOLD : 0);

    wattron(win, borderAttr);
    mvwaddstr(win, inspY, 0, "├");
    for (int x = 1; x < mx - 1; ++x) {
      mvwaddstr(win, inspY, x, "─");
    }
    mvwaddstr(win, inspY, mx - 1, "┤");
    wattroff(win, borderAttr);

    if (safeSelectedIndex < paneFiles.size()) {
      const auto& selFile = paneFiles[safeSelectedIndex];
      FileDetails details = getFileDetails(selFile.path);
      FileStyle selStyle = getFileStyle(selFile.name, selFile.extension, selFile.is_directory, selFile.is_empty_directory);
      if (selFile.is_symlink) {
        selStyle.icon = ICON_LINK;
      }

      // Title badge on divider line (Icon + Filename)
      std::string nameStr = selFile.name + (selFile.is_directory ? "/" : "");
      int maxBadgeW = mx - 36;
      if (maxBadgeW < 8) maxBadgeW = 8;
      if ((int)utf8_length(nameStr) > maxBadgeW) {
        nameStr = utf8_safe_truncate(nameStr, maxBadgeW - 3) + "...";
      }
      wattron(win, COLOR_PAIR(selStyle.pair) | A_BOLD);
      mvwprintw(win, inspY, 2, " %s ", selStyle.icon);
      wattroff(win, COLOR_PAIR(selStyle.pair) | A_BOLD);

      wattron(win, COLOR_PAIR(18) | A_BOLD);
      mvwprintw(win, inspY, 2 + (int)utf8_length(selStyle.icon) + 2, "%s ", nameStr.c_str());
      wattroff(win, COLOR_PAIR(18) | A_BOLD);

      // Scroll indicator in center of divider line if more items below
      if ((paneGridScrollRow + visibleRows) * numCols < paneFiles.size()) {
        wattron(win, COLOR_PAIR(18) | A_BOLD);
        mvwprintw(win, inspY, (mx - 7) / 2, " ▼ ▼ ▼ ");
        wattroff(win, COLOR_PAIR(18) | A_BOLD);
      }

      // Position / Selection badge on right
      std::string posBadge = " 󰋚 " + std::to_string(safeSelectedIndex + 1) + " of " + std::to_string(paneFiles.size()) + " ";
      if (!paneMultiSelection.empty()) {
        posBadge += "• " + std::to_string(paneMultiSelection.size()) + " sel ";
      }
      int posPair = paneMultiSelection.empty() ? 18 : 9;
      wattron(win, COLOR_PAIR(posPair) | A_BOLD);
      mvwprintw(win, inspY, mx - 2 - (int)utf8_length(posBadge), "%s", posBadge.c_str());
      wattroff(win, COLOR_PAIR(posPair) | A_BOLD);

      // Clear content lines and draw vertical side borders
      for (int y = inspY + 1; y < my - 1; ++y) {
        wattron(win, borderAttr);
        mvwaddstr(win, y, 0, "│");
        mvwaddstr(win, y, mx - 1, "│");
        wattroff(win, borderAttr);
        for (int x = 1; x < mx - 1; ++x) {
          mvwaddch(win, y, x, ' ');
        }
      }

      // Determine vertical placement of inspector content lines for generous, responsive line spacing
      int innerH = (my - 1) - (inspY + 1);
      int line1Y = -1;
      int line2Y = -1;
      int line3Y = -1;

      if (innerH <= 1) {
        line1Y = inspY + 1;
      } else if (innerH == 2) {
        line1Y = inspY + 1;
        line2Y = inspY + 2;
      } else if (innerH == 3) {
        line1Y = inspY + 1;
        line2Y = inspY + 2;
        line3Y = inspY + 3;
      } else if (innerH == 4) {
        line1Y = inspY + 1;
        line2Y = inspY + 2;
        line3Y = inspY + 4; // 1 blank line before actions
      } else if (innerH == 5) {
        // Double spaced throughout!
        line1Y = inspY + 1;
        line2Y = inspY + 3;
        line3Y = inspY + 5;
      } else if (innerH == 6) {
        // Double spaced with top padding
        line1Y = inspY + 2;
        line2Y = inspY + 4;
        line3Y = inspY + 6;
      } else if (innerH == 7) {
        // Symmetrically double spaced with top and bottom padding
        line1Y = inspY + 2;
        line2Y = inspY + 4;
        line3Y = inspY + 6;
      } else {
        int pad = (innerH - 5) / 2;
        line1Y = inspY + 1 + pad;
        line2Y = line1Y + 2;
        line3Y = line2Y + 2;
      }

      // Content Line 1: Type, Dimensions (if image), Size, Date, Permissions
      int curX = 2;
      if (line1Y > 0 && line1Y < my - 1) {
        std::string ext = selFile.extension;
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        uintmax_t dirItemCount = selFile.is_directory ? getCachedDirItemCount(selFile.path) : 0;
        std::string typeLabel = getFileTypeDescription(selFile.extension, selFile.is_directory, selFile.is_symlink, 0, dirItemCount);

        wattron(win, COLOR_PAIR(selStyle.pair) | A_BOLD);
        mvwprintw(win, line1Y, curX, "%s", typeLabel.c_str());
        wattroff(win, COLOR_PAIR(selStyle.pair) | A_BOLD);
        curX += (int)utf8_length(typeLabel);

        auto printSep = [&](int y, int& x) {
          if (x + 5 < mx - 2) {
            wattron(win, COLOR_PAIR(6) | A_DIM);
            mvwprintw(win, y, x, "  │  ");
            wattroff(win, COLOR_PAIR(6) | A_DIM);
            x += 5;
          }
        };

        // Image dimensions if image
        int imgW = 0, imgH = 0;
        if (IMAGE_EXTS.count(ext) && getImageDimensions(selFile.path.string(), imgW, imgH)) {
          printSep(line1Y, curX);
          std::string asp = getAspectRatioLabel(imgW, imgH);
          std::string dimStr = "󰍹 " + std::to_string(imgW) + "×" + std::to_string(imgH);
          if (!asp.empty()) dimStr += " (" + asp + ")";
          if (curX + (int)utf8_length(dimStr) < mx - 2) {
            wattron(win, COLOR_PAIR(18) | A_BOLD);
            mvwprintw(win, line1Y, curX, "%s", dimStr.c_str());
            wattroff(win, COLOR_PAIR(18) | A_BOLD);
            curX += (int)utf8_length(dimStr);
          }
        }

        // Size segment
        std::string sizeStr;
        if (selFile.is_directory) {
          uintmax_t dsz = selFile.size;
          if (dsz == SIZE_CALCULATING) {
            std::lock_guard<std::mutex> cLock(cacheMutex);
            auto it = dirSizeCache.find(selFile.path.string());
            if (it != dirSizeCache.end()) dsz = it->second;
          }
          if (dsz != SIZE_CALCULATING && dsz > 0) {
            sizeStr = formatSize(dsz);
          } else {
            sizeStr = selFile.is_empty_directory ? "empty" : "folder";
          }
        } else {
          sizeStr = formatSize(selFile.size);
        }
        std::string sizeSeg = "󰋊 " + sizeStr;
        printSep(line1Y, curX);
        if (curX + (int)utf8_length(sizeSeg) < mx - 2) {
          wattron(win, COLOR_PAIR(2) | A_BOLD);
          mvwprintw(win, line1Y, curX, "%s", sizeSeg.c_str());
          wattroff(win, COLOR_PAIR(2) | A_BOLD);
          curX += (int)utf8_length(sizeSeg);
        }

        // Modified date segment
        std::string dateVal = selFile.modified_time_str.empty() ? details.modifyTime : selFile.modified_time_str;
        std::string dateSeg = "󰔠 " + dateVal;
        printSep(line1Y, curX);
        if (curX + (int)utf8_length(dateSeg) < mx - 2) {
          wattron(win, COLOR_PAIR(6));
          mvwprintw(win, line1Y, curX, "%s", dateSeg.c_str());
          wattroff(win, COLOR_PAIR(6));
          curX += (int)utf8_length(dateSeg);
        }

        // Permissions segment
        std::string permSeg = " " + details.permissionsSymbolic;
        if (!details.ownerName.empty()) permSeg += " (" + details.ownerName + ")";
        printSep(line1Y, curX);
        if (curX + (int)utf8_length(permSeg) < mx - 2) {
          wattron(win, COLOR_PAIR(6) | A_DIM);
          mvwprintw(win, line1Y, curX, "%s", permSeg.c_str());
          wattroff(win, COLOR_PAIR(6) | A_DIM);
          curX += (int)utf8_length(permSeg);
        }
      }

      // Content Line 2: Full Path with Breadcrumb Highlighting
      if (line2Y > 0 && line2Y < my - 1) {
        int pX = 2;
        wattron(win, COLOR_PAIR(18) | A_BOLD);
        mvwprintw(win, line2Y, pX, " ");
        wattroff(win, COLOR_PAIR(18) | A_BOLD);
        pX += 2;

        fs::path parentP = selFile.path.parent_path();
        std::string parentStr = parentP.string();
        if (!parentStr.empty() && parentStr.back() != '/') {
          parentStr += "/";
        }
        std::string fileStr = selFile.name + (selFile.is_directory ? "/" : "");
        if (selFile.is_symlink && !details.symlinkTarget.empty()) {
          fileStr += " 󰌷 " + details.symlinkTarget;
        }

        std::string quickTips = "[Enter] Open  [Space] Select  [s] Sort  [V] Columns";
        int maxPathW = mx - pX - 2;
        if (line3Y <= 0 && maxPathW > (int)quickTips.length() + 25) {
          maxPathW -= ((int)quickTips.length() + 4);
        }

        int fileLen = (int)utf8_length(fileStr);
        int parentLen = (int)utf8_length(parentStr);
        if (parentLen + fileLen <= maxPathW) {
          wattron(win, COLOR_PAIR(6) | A_DIM);
          mvwprintw(win, line2Y, pX, "%s", parentStr.c_str());
          wattroff(win, COLOR_PAIR(6) | A_DIM);
          pX += parentLen;

          wattron(win, COLOR_PAIR(selStyle.pair) | A_BOLD);
          mvwprintw(win, line2Y, pX, "%s", fileStr.c_str());
          wattroff(win, COLOR_PAIR(selStyle.pair) | A_BOLD);
        } else {
          std::string fullPathStr = parentStr + fileStr;
          std::string dispP = utf8_safe_truncate(fullPathStr, maxPathW);
          wattron(win, COLOR_PAIR(7));
          mvwprintw(win, line2Y, pX, "%s", dispP.c_str());
          wattroff(win, COLOR_PAIR(7));
        }

        if (line3Y <= 0 && maxPathW > (int)quickTips.length() + 25) {
          wattron(win, COLOR_PAIR(6) | A_DIM);
          mvwprintw(win, line2Y, mx - 2 - quickTips.length(), "%s", quickTips.c_str());
          wattroff(win, COLOR_PAIR(6) | A_DIM);
        }
      }

      // Content Line 3: Navigation & Shortcut pills
      if (line3Y > 0 && line3Y < my - 1) {
        int tipX = 2;
        wattron(win, COLOR_PAIR(1) | A_BOLD);
        mvwprintw(win, line3Y, tipX, "󰌌 Actions: ");
        wattroff(win, COLOR_PAIR(1) | A_BOLD);
        tipX += 11;

        auto printPill = [&](const std::string& key, const std::string& label) {
          if (tipX + (int)key.length() + (int)label.length() + 4 < mx - 2) {
            wattron(win, COLOR_PAIR(18) | A_BOLD);
            mvwprintw(win, line3Y, tipX, "[%s]", key.c_str());
            wattroff(win, COLOR_PAIR(18) | A_BOLD);
            tipX += (int)key.length() + 2;

            wattron(win, COLOR_PAIR(6));
            mvwprintw(win, line3Y, tipX, " %s  ", label.c_str());
            wattroff(win, COLOR_PAIR(6));
            tipX += (int)label.length() + 3;
          }
        };

        printPill("Enter/l", "Open");
        printPill("Space/v", "Select");
        printPill("h/Back", "Parent");
        printPill("s", "Sort");
        printPill("P", "Pin");
        printPill("V", "Columns Mode");
      }
    }
  }

  wnoutrefresh(win);
}

void FileManager::drawCurrent() {
  if (isDualPaneMode) {
    size_t leftIdx = leftTabIndex;
    if (activeTabIndex == leftIdx) {
      drawPane(winCurrent, currentPath, currentFiles, selectedIndex, scrollOffset, multiSelection,
               isSearching, isTrashMode, true, isDiskUsageMode);
    } else {
      loadInactiveTabDirectoryIfNeeded(leftIdx);
      drawPane(winCurrent, tabs[leftIdx].currentPath, tabs[leftIdx].currentFiles,
               tabs[leftIdx].selectedIndex, tabs[leftIdx].scrollOffset,
               tabs[leftIdx].multiSelection, tabs[leftIdx].isSearching, tabs[leftIdx].isTrashMode,
               false, tabs[leftIdx].isDiskUsageMode);
    }
    return;
  }

  if (viewMode == ViewMode::VIEW_GRID) {
    drawGridPane(winCurrent, currentPath, currentFiles, selectedIndex, gridScrollRow, multiSelection,
                 isSearching, isTrashMode, !focusPinned, isDiskUsageMode);
    return;
  }

  drawPane(winCurrent, currentPath, currentFiles, selectedIndex, scrollOffset, multiSelection,
           isSearching, isTrashMode, !focusPinned, isDiskUsageMode);
}

void FileManager::drawPreview() {
  if (viewMode == ViewMode::VIEW_GRID) {
    return;
  }
  if (!winPreview) {
    if (lastWasDirectRender) {
      clearDirectRender();
    }
    return;
  }
  if (isDualPaneMode) {
    if (lastWasDirectRender) {
      clearDirectRender();
    }
    size_t rightIdx = rightTabIndex;
    if (activeTabIndex == rightIdx) {
      drawPane(winPreview, currentPath, currentFiles, selectedIndex, scrollOffset, multiSelection,
               isSearching, isTrashMode, true, isDiskUsageMode);
    } else {
      loadInactiveTabDirectoryIfNeeded(rightIdx);
      drawPane(winPreview, tabs[rightIdx].currentPath, tabs[rightIdx].currentFiles,
               tabs[rightIdx].selectedIndex, tabs[rightIdx].scrollOffset,
               tabs[rightIdx].multiSelection, tabs[rightIdx].isSearching,
               tabs[rightIdx].isTrashMode, false, tabs[rightIdx].isDiskUsageMode);
    }
    return;
  }

  bool isSameImageAlreadyDrawn = false;
  bool isNextImageOrVideo = false;
  bool isNextCached = false;
  if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
    const auto& nextFile = currentFiles[selectedIndex];
    std::string extLower = nextFile.extension;
    std::transform(extLower.begin(), extLower.end(), extLower.begin(), ::tolower);
    bool isArchive =
        (extLower == ".zip" || extLower == ".tar" || extLower == ".gz" || extLower == ".tgz" ||
         extLower == ".rar" || extLower == ".bz2" || extLower == ".xz" || extLower == ".7z");
    bool isAudio =
        (extLower == ".mp3" || extLower == ".wav" || extLower == ".flac" || extLower == ".ogg" ||
         extLower == ".m4a" || extLower == ".aac" || extLower == ".opus" || extLower == ".wma");
    bool isCode = isCodeFile(nextFile.extension);
    bool isPdf = (extLower == ".pdf");
    bool isVid = VIDEO_EXTS.count(extLower);
    bool isImg = IMAGE_EXTS.count(extLower);
    bool isTextPreviewable = isCode || isArchive || isAudio || isPdf;

    isNextImageOrVideo = (isVid || isImg) && !isTextPreviewable;
    if (isNextImageOrVideo && !lastDrawnPath.empty() && nextFile.path.string() == lastDrawnPath) {
      isSameImageAlreadyDrawn = true;
    }
    if (isNextImageOrVideo) {
      std::lock_guard<std::mutex> lock(previewMutex);
      auto it = sessionImageCache.find(nextFile.path.string());
      if (it != sessionImageCache.end()) {
        isNextCached = true;
      }
    }
  }

  pendingDirectRenderType = PreviewType::NONE;
  if (!isNextImageOrVideo) {
    if (lastWasDirectRender) {
      clearDirectRender();
    }
    werase(winPreview);
  } else {
    if (!lastWasDirectRender || !isNextCached) {
      // If transitioning from non-image OR the next image is not yet cached (needs generation),
      // clear previous direct render immediately so the old image never lingers and confuses the
      // user!
      if (lastWasDirectRender) {
        clearDirectRender();
      }
      werase(winPreview);
    } else {
      // Transitioning from image to image and the next image is already in memory cache
      // (or staying on the same image).
      // Clear ONLY the header lines (rows 1 to contentStart - 1).
      // Leaving the image area untouched in ncurses so doupdate() does NOT
      // write spaces over Kitty graphics cells, enabling a seamless in-place swap!
      int pW = getmaxx(winPreview);
      int cStart = getPreviewContentStartLine();
      for (int y = 1; y < cStart; ++y) {
        wmove(winPreview, y, 1);
        for (int x = 1; x < pW - 1; ++x) {
          waddch(winPreview, ' ');
        }
      }
    }
  }
  wattron(winPreview, COLOR_PAIR(6));
  drawRoundedBox(winPreview);
  wattroff(winPreview, COLOR_PAIR(6));

  wattron(winPreview, A_BOLD | COLOR_PAIR(5));
  if (isDiskUsageMode) {
    mvwprintw(winPreview, 0, 2, " 󰈐 Disk Usage Preview ");
  } else {
    mvwprintw(winPreview, 0, 2, " 󰮫 Preview ");
  }
  wattroff(winPreview, A_BOLD | COLOR_PAIR(5));

  if (currentFiles.empty() || selectedIndex >= currentFiles.size()) {
    previewScrollOffset = 0;
    previewTotalLines = 0;
    lastPreviewScrolledPath = "";
    wnoutrefresh(winPreview);
    return;
  }
  const auto& file = currentFiles[selectedIndex];
  if (file.path.string() != lastPreviewScrolledPath) {
    previewScrollOffset = 0;
    lastPreviewScrolledPath = file.path.string();
  }
  int maxW = getmaxx(winPreview) - 4;
  int maxH = getmaxy(winPreview) - 2;

  // Header info with better colors
  wattron(winPreview, A_BOLD | COLOR_PAIR(1));
  std::string dispName = file.name;
  int titleMaxW = getmaxx(winPreview) - 8;
  if (titleMaxW < 5)
    titleMaxW = 5;
  if ((int)dispName.length() > titleMaxW) {
    int limit = titleMaxW - 3;
    if (limit < 1)
      limit = 1;
    dispName = utf8_safe_truncate(dispName, limit);
  }
  mvwprintw(winPreview, 1, 2, " %s ", dispName.c_str());
  wattroff(winPreview, A_BOLD | COLOR_PAIR(1));

  wattron(winPreview, A_DIM);
  std::string previewSizeStr;
  if (file.is_directory) {
    if (file.path.string().find("/gvfs/") != std::string::npos) {
      previewSizeStr = "DIR";
    } else {
      uintmax_t sizeVal = 0;
      bool cached = false;
      {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto it = dirSizeCache.find(file.path.string());
        if (it != dirSizeCache.end()) {
          sizeVal = it->second;
          cached = true;
        }
      }
      if (cached) {
        previewSizeStr = formatSize(sizeVal);
      } else {
        previewSizeStr = "Calculating...";
        std::lock_guard<std::mutex> qLock(queueMutex);
        bool alreadyQueued = false;
        for (const auto& job : sizeQueue) {
          if (job.path == file.path) {
            alreadyQueued = true;
            break;
          }
        }
        if (!alreadyQueued) {
          sizeQueue.push_back({file.path, currentViewId.load()});
          queueCv.notify_one();
        }
      }
    }
  } else {
    previewSizeStr = formatSize(file.size);
  }
  if (isDiskUsageMode) {
    uintmax_t totalDir = 0;
    for (const auto& f : currentFiles) {
      if (f.is_directory) {
        std::lock_guard<std::mutex> cLock(cacheMutex);
        auto it = dirSizeCache.find(f.path.string());
        if (it != dirSizeCache.end())
          totalDir += it->second;
      } else {
        totalDir += f.size;
      }
    }
    uintmax_t itemSz = file.size;
    if (file.is_directory) {
      std::lock_guard<std::mutex> cLock(cacheMutex);
      auto it = dirSizeCache.find(file.path.string());
      if (it != dirSizeCache.end())
        itemSz = it->second;
    }
    double pct = (totalDir > 0 && itemSz > 0) ? ((double)itemSz / (double)totalDir * 100.0) : 0.0;
    mvwprintw(winPreview, 2, 2, " Size: %s (%.1f%% of folder)", previewSizeStr.c_str(), pct);
  } else {
    mvwprintw(winPreview, 2, 2, " Size: %s", previewSizeStr.c_str());
  }

  std::string typeStr;
  if (file.is_symlink) {
    typeStr = "Symlink -> ";
    if (!file.symlink_target_exists) {
      typeStr += "[Broken]";
    } else if (file.is_symlink_directory) {
      typeStr += "Directory";
    } else {
      typeStr += (file.extension.empty() ? "File" : file.extension.c_str());
    }
  } else {
    typeStr = file.is_directory ? "Directory"
                                : (file.extension.empty() ? "File" : file.extension.c_str());
  }
  mvwprintw(winPreview, 3, 2, " Type: %s", typeStr.c_str());
  mvwprintw(winPreview, 4, 2, " Modified: %s", getFileModifiedTime(file.path).c_str());
  wattroff(winPreview, A_DIM);

  int dividerLine = 5;
  if (isTrashMode) {
    TrashInfo ti = getTrashInfo(file.path);
    std::string orig = ti.originalPath;
    int maxPathW = getmaxx(winPreview) - 15;
    if (maxPathW < 10)
      maxPathW = 10;
    if ((int)orig.length() > maxPathW) {
      orig = utf8_safe_truncate_left(orig, maxPathW - 3);
    }
    wattron(winPreview, A_DIM);
    mvwprintw(winPreview, 5, 2, " Original: %s", orig.c_str());
    mvwprintw(winPreview, 6, 2, " Deleted:  %s", ti.deletionDate.c_str());
    wattroff(winPreview, A_DIM);
    dividerLine = 7;
  } else if (file.is_symlink) {
    wattron(winPreview, A_DIM);
    mvwprintw(winPreview, 5, 2, " Target: %s", file.symlink_target.c_str());
    wattroff(winPreview, A_DIM);
    dividerLine = 6;
  }

  wattron(winPreview, COLOR_PAIR(6));
  for (int i = 1; i < getmaxx(winPreview) - 1; ++i)
    mvwaddstr(winPreview, dividerLine, i, "─");
  wattroff(winPreview, COLOR_PAIR(6));

  std::string extLower = file.extension;
  std::transform(extLower.begin(), extLower.end(), extLower.begin(), ::tolower);

  bool isVid = VIDEO_EXTS.count(extLower);
  bool isImg = IMAGE_EXTS.count(extLower);
  bool isCode = isCodeFile(extLower);
  bool isArchive =
      (extLower == ".zip" || extLower == ".tar" || extLower == ".gz" || extLower == ".tgz" ||
       extLower == ".rar" || extLower == ".bz2" || extLower == ".xz" || extLower == ".7z");
  bool isAudio =
      (extLower == ".mp3" || extLower == ".wav" || extLower == ".flac" || extLower == ".ogg" ||
       extLower == ".m4a" || extLower == ".aac" || extLower == ".opus" || extLower == ".wma");
  bool isPdf = (extLower == ".pdf");
  bool isTextPreviewable = isCode || isArchive || isAudio || isPdf;

  bool isDoc = (extLower == ".doc" || extLower == ".docx");
  bool isXls = (extLower == ".xls" || extLower == ".xlsx");
  bool isPpt = (extLower == ".ppt" || extLower == ".pptx");

  int contentStart = getPreviewContentStartLine();

  if (file.is_directory) {
    wattron(winPreview, COLOR_PAIR(1) | A_BOLD);
    mvwprintw(winPreview, contentStart, 2, "󰉖 Content:");
    wattroff(winPreview, COLOR_PAIR(1) | A_BOLD);
    try {
      std::vector<fs::directory_entry> subEntries;
      for (const auto& entry :
           fs::directory_iterator(file.path, fs::directory_options::skip_permission_denied)) {
        std::string fn = entry.path().filename().string();
        if (!showHidden && !fn.empty() && fn.front() == '.')
          continue;
        subEntries.push_back(entry);
      }
      std::sort(subEntries.begin(), subEntries.end(), [](const auto& a, const auto& b) {
        return a.path().filename().string() < b.path().filename().string();
      });

      previewDirTotalEntries = (int)subEntries.size();
      previewTotalLines = previewDirTotalEntries;
      int limit = height - 3 - (contentStart + 1);
      if (previewScrollOffset >= previewDirTotalEntries) {
        previewScrollOffset = std::max(0, previewDirTotalEntries - limit);
      }
      if (previewScrollOffset < 0)
        previewScrollOffset = 0;

      int line = contentStart + 1;
      for (size_t i = previewScrollOffset; i < subEntries.size() && line < height - 3; ++i) {
        const auto& entry = subEntries[i];
        std::string subName = entry.path().filename().string();
        int maxSubW = getmaxx(winPreview) - 8;
        if (maxSubW < 5)
          maxSubW = 5;
        if ((int)subName.length() > maxSubW) {
          int limitW = maxSubW - 3;
          if (limitW < 1)
            limitW = 1;
          subName = utf8_safe_truncate(subName, limitW);
        }

        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        bool isSubSym = fs::is_symlink(fs::symlink_status(entry.path()));
        bool isSubDir = false;
        if (isSubSym) {
          try {
            fs::path resSub = fs::read_symlink(entry.path());
            if (resSub.is_relative()) {
              resSub = entry.path().parent_path() / resSub;
            }
            isSubDir = fs::is_directory(resSub);
          } catch (...) {
          }
        } else {
          isSubDir = fs::is_directory(entry);
        }

        bool isSubDirEmpty = false;
        if (isSubDir) {
          try {
            isSubDirEmpty = (fs::directory_iterator(entry.path()) == fs::directory_iterator());
          } catch (...) {
          }
        }
        FileStyle s =
            getFileStyle(entry.path().filename().string(), ext, isSubDir, isSubDirEmpty);
        if (isSubSym) {
          s.icon = ICON_LINK;
        }

        wattron(winPreview, COLOR_PAIR(s.pair));
        mvwprintw(winPreview, line++, 4, "%s %s", s.icon, subName.c_str());
        wattroff(winPreview, COLOR_PAIR(s.pair));
      }

      if (previewDirTotalEntries > limit) {
        wattron(winPreview, COLOR_PAIR(6) | A_DIM);
        int previewW = getmaxx(winPreview);
        std::string indicator =
            "[" + std::to_string(previewScrollOffset + 1) + "-" +
            std::to_string(std::min(previewScrollOffset + limit, previewDirTotalEntries)) + "/" +
            std::to_string(previewDirTotalEntries) + "]";
        if (previewW > (int)indicator.length() + 16) {
          mvwprintw(winPreview, 0, previewW - (int)indicator.length() - 2, "%s",
                    indicator.c_str());
        }
        wattroff(winPreview, COLOR_PAIR(6) | A_DIM);
      }
    } catch (...) {
    }
    wnoutrefresh(winPreview);
  } else if (isDoc || isXls || isPpt) {
    wattron(winPreview, COLOR_PAIR(8));
    if (isDoc)
      mvwprintw(winPreview, contentStart, 2, " [Word Document - No Preview] ");
    else if (isXls)
      mvwprintw(winPreview, contentStart, 2, " [Excel Spreadsheet - No Preview] ");
    else if (isPpt)
      mvwprintw(winPreview, contentStart, 2, " [PowerPoint Presentation - No Preview] ");
    wattroff(winPreview, COLOR_PAIR(8));
    wnoutrefresh(winPreview);
  } else if (isVid || isImg || isTextPreviewable) {
    bool isGvfs = (file.path.string().find("/gvfs/") != std::string::npos);
    if ((isVid || isImg) && isGvfs) {
      clearDirectRender();
      wattron(winPreview, COLOR_PAIR(8));
      mvwprintw(winPreview, contentStart, 2, " [Media File - No Preview on MTP] ");
      wattroff(winPreview, COLOR_PAIR(8));
      wnoutrefresh(winPreview);
    } else if ((isVid || isImg) &&
               (!isCommandAvailable("ffmpeg") || !isCommandAvailable("ffprobe"))) {
      clearDirectRender();
      wattron(winPreview, COLOR_PAIR(8));
      mvwprintw(winPreview, contentStart, 2,
                " [Media File - Install ffmpeg & ffprobe for preview] ");
      wattroff(winPreview, COLOR_PAIR(8));
      wnoutrefresh(winPreview);
    } else {
      PreviewType type = isTextPreviewable ? PreviewType::TEXT : PreviewType::IMAGE;
      bool match = false;
      {
        std::lock_guard<std::mutex> lock(previewMutex);
        if (type == PreviewType::IMAGE) {
          auto it = sessionImageCache.find(file.path.string());
          if (it != sessionImageCache.end()) {
            auto kit = std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(),
                                 file.path.string());
            if (kit != sessionImageCacheKeys.end()) {
              sessionImageCacheKeys.erase(kit);
            }
            sessionImageCacheKeys.push_back(file.path.string());

            cachedBase64 = it->second.b64;
            cachedImgW = it->second.w;
            cachedImgH = it->second.h;
            cachedPath = file.path.string();
            requestedPath = file.path.string();
          }
        }
        if (cachedPath == file.path.string())
          match = true;
      }
      if (match) {
        if (isTextPreviewable) {
          drawCachedTextPreview();
        } else {
          if (cachedBase64.empty()) {
            if (lastWasDirectRender) {
              clearDirectRender();
            }
            wattron(winPreview, COLOR_PAIR(8));
            mvwprintw(winPreview, contentStart, 2, " [Image Preview Unavailable] ");
            wattroff(winPreview, COLOR_PAIR(8));
          } else if (!isSameImageAlreadyDrawn) {
            pendingDirectRenderType = PreviewType::IMAGE;
          }
        }
      } else {
        wattron(winPreview, A_ITALIC | A_DIM);
        mvwprintw(winPreview, contentStart, 4, "Generating preview...");
        wattroff(winPreview, A_ITALIC | A_DIM);
        if (requestedPath != file.path.string()) {
          startAsyncPreview(file.path.string(), type, maxH - (contentStart + 1), maxW);
        }
      }
    }
  } else {
    if (is_binary_file(file.path.string())) {
      wattron(winPreview, COLOR_PAIR(8));
      mvwprintw(winPreview, contentStart, 2, " [Binary File - No Preview] ");
      wattroff(winPreview, COLOR_PAIR(8));
    } else {
      std::ifstream f(file.path);
      if (f.is_open()) {
        std::vector<std::string> rawLines;
        std::string lineStr;
        while (std::getline(f, lineStr) && rawLines.size() < 3000) {
          std::replace(lineStr.begin(), lineStr.end(), '\t', ' ');
          if (extLower == ".gthumb") {
            rawLines.push_back(lineStr);
          } else {
            for (size_t i = 0; i < lineStr.length(); i += maxW) {
              rawLines.push_back(lineStr.substr(i, maxW));
            }
          }
        }
        int total = (int)rawLines.size();
        previewTotalLines = total;
        int limit = height - 3 - contentStart;
        if (previewScrollOffset >= total) {
          previewScrollOffset = std::max(0, total - limit);
        }
        if (previewScrollOffset < 0)
          previewScrollOffset = 0;
        int line = contentStart;
        for (int i = previewScrollOffset; i < total && line < height - 3; ++i) {
          if (extLower == ".gthumb") {
            wprintw_ansi(winPreview, line++, 2, rawLines[i], maxW);
          } else {
            mvwprintw(winPreview, line++, 2, "%s", rawLines[i].c_str());
          }
        }
        if (total > limit) {
          wattron(winPreview, COLOR_PAIR(6) | A_DIM);
          int previewW = getmaxx(winPreview);
          std::string indicator = "[" + std::to_string(previewScrollOffset + 1) + "-" +
                                  std::to_string(std::min(previewScrollOffset + limit, total)) +
                                  "/" + std::to_string(total) + "]";
          if (previewW > (int)indicator.length() + 16) {
            mvwprintw(winPreview, 0, previewW - (int)indicator.length() - 2, "%s",
                      indicator.c_str());
          }
          wattroff(winPreview, COLOR_PAIR(6) | A_DIM);
        }
      }
    }
  }
  wnoutrefresh(winPreview);
}

void FileManager::flushScreen() {
  std::cout << "\033[?2026h" << std::flush;
  wnoutrefresh(stdscr);
  doupdate();
  fflush(stdout);

  if (viewMode == ViewMode::VIEW_GRID) {
    drawGridKittyThumbnails();
  } else if (pendingDirectRenderType != PreviewType::NONE) {
    drawFromCache(pendingDirectRenderType);
    pendingDirectRenderType = PreviewType::NONE;
  }
  std::cout << "\033[?2026l" << std::flush;
}

