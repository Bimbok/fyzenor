#include "file_manager.h"
#include "text_viewer.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::string lowercaseExtension(std::string extension) {
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

std::vector<std::string> directoryViewerLines(const fs::path& directory, bool showHidden) {
  std::vector<fs::directory_entry> entries;
  std::error_code ec;
  fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
  const fs::directory_iterator end;
  for (; it != end; it.increment(ec)) {
    if (ec) {
      ec.clear();
      continue;
    }
    const std::string name = it->path().filename().string();
    if (!showHidden && !name.empty() && name.front() == '.')
      continue;
    entries.push_back(*it);
    if (entries.size() >= 10000)
      break;
  }
  std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
    return left.path().filename().string() < right.path().filename().string();
  });

  std::vector<std::string> lines;
  lines.reserve(entries.size() + 1);
  for (const auto& entry : entries) {
    std::error_code entryEc;
    const bool isSymlink = entry.is_symlink(entryEc);
    const bool isDirectory = entry.is_directory(entryEc);
    std::string extension = lowercaseExtension(entry.path().extension().string());
    FileStyle style = getFileStyle(entry.path().filename().string(), extension, isDirectory);
    std::string line = std::string(isSymlink ? ICON_LINK : style.icon) +
                       entry.path().filename().string();
    if (isDirectory)
      line += '/';
    if (isSymlink) {
      const fs::path target = fs::read_symlink(entry.path(), entryEc);
      if (!entryEc)
        line += " -> " + target.string();
    }
    lines.push_back(line);
  }
  if (entries.size() >= 10000)
    lines.push_back("... directory listing capped at 10000 entries ...");
  if (lines.empty())
    lines.push_back("(empty directory)");
  return lines;
}

} // namespace

void FileManager::drawFullScreenPreview() {
  clearDirectRender();
  pendingDirectRenderType = PreviewType::NONE;
  if (currentFiles.empty() || selectedIndex >= currentFiles.size() || height < 8 || width < 30) {
    if (height >= 8 && width >= 30)
      setStatus("Full preview: no file selected");
    return;
  }

  const FileEntry file = currentFiles[selectedIndex];
  int viewH = height;
  int viewW = width;
  int contentRows = viewH - 5;
  const bool restoreSidePreview = winPreview && !isDualPaneMode && !hidePreview &&
                                  viewMode == ViewMode::VIEW_COLUMNS;

  bool directoryOnly = file.is_directory;
  bool isImage = false;
  std::string overrideCommand;
  std::string previewKey = file.path.string();
  std::vector<std::string> viewerLines;

  if (isArchiveMode) {
    previewKey = archiveFile.string() + "::" + file.path.string();
    if (directoryOnly) {
      viewerLines = {"Directory inside archive", "", "Press e in the archive view to extract it."};
    } else {
      overrideCommand = ArchiveBrowser::previewCommand(archiveFile, file.path.string());
    }
  } else if (directoryOnly) {
    viewerLines = directoryViewerLines(file.path, showHidden);
  } else {
    const std::string extension = lowercaseExtension(file.extension);
    const bool isVideo = VIDEO_EXTS.count(extension) > 0;
    const bool isImageExtension = IMAGE_EXTS.count(extension) > 0;
    const bool isText = isCodeFile(extension, file.name) ||
                        isPreviewableArchive(extension, file.name) ||
                        isPreviewableAudio(extension) || extension == ".pdf";
    isImage = (isVideo || isImageExtension) && !isText;
    const bool isGvfs = file.path.string().find("/gvfs/") != std::string::npos;
    if (isImage && isGvfs) {
      setStatus("Full preview: media previews are unavailable on MTP/GVFS");
      return;
    }
    if (isImage && (!isCommandAvailable("ffmpeg") || !isCommandAvailable("ffprobe"))) {
      setStatus("Full preview: install ffmpeg and ffprobe for media thumbnails");
      return;
    }
  }

  const PreviewType previewType = isImage ? PreviewType::IMAGE : PreviewType::TEXT;
  WINDOW* viewWin = newwin(viewH, viewW, 0, 0);
  if (!viewWin)
    return;
  keypad(viewWin, TRUE);
  wtimeout(viewWin, 100);

  const bool needsAsyncLoad = !directoryOnly;
  if (needsAsyncLoad)
    startAsyncPreview(previewKey, previewType, viewH - 4, viewW - 4, overrideCommand, true);

  bool ready = !needsAsyncLoad;
  bool needsRedraw = true;
  bool showLineNumbers = false;
  bool wrapLines = true;
  bool closeViewer = false;
  int scroll = 0;
  std::vector<TextViewerRow> rows;
  bool layoutDirty = true;
  std::string imageBase64;
  int imageWidth = 0;
  int imageHeight = 0;

  auto drawFrame = [&](const std::string& subtitle) {
    werase(viewWin);
    wattron(viewWin, COLOR_PAIR(6) | A_BOLD);
    drawRoundedBox(viewWin);
    wattroff(viewWin, COLOR_PAIR(6) | A_BOLD);
    wattron(viewWin, COLOR_PAIR(1) | A_BOLD);
    const std::string title = isImage ? " Full Media Preview " : " Full Preview ";
    mvwprintw(viewWin, 0, 2, "%s", title.c_str());
    wattroff(viewWin, COLOR_PAIR(1) | A_BOLD);

    wattron(viewWin, A_DIM);
    mvwprintw(viewWin, 1, 2, "%s", utf8_safe_truncate(subtitle, viewW - 6).c_str());
    wattroff(viewWin, A_DIM);
    wattron(viewWin, COLOR_PAIR(6));
    for (int x = 1; x < viewW - 1; ++x)
      mvwaddstr(viewWin, 2, x, "─");
    wattroff(viewWin, COLOR_PAIR(6));
  };

  const std::string subtitle = file.name + "  -  " + previewKey;
  while (!closeViewer) {
    if (!ready) {
      {
        std::lock_guard<std::mutex> lock(previewMutex);
        if (imageReady && cachedPath == previewKey) {
          if (isImage) {
            imageBase64 = cachedBase64;
            imageWidth = cachedImgW;
            imageHeight = cachedImgH;
          } else {
            viewerLines = cachedTextLines;
          }
          ready = true;
          needsRedraw = true;
        }
      }
      if (!ready) {
        if (needsRedraw) {
          drawFrame(subtitle);
          wattron(viewWin, A_ITALIC | A_DIM);
          mvwprintw(viewWin, 4, 3, "Generating full-screen preview...");
          mvwprintw(viewWin, 6, 3, "Press q, Esc, F, or F7 to cancel.");
          wattroff(viewWin, A_ITALIC | A_DIM);
          wrefresh(viewWin);
          needsRedraw = false;
        }
      }
    }

    if (ready && needsRedraw) {
      if (isImage) {
        drawFrame(subtitle);
        wattron(viewWin, A_DIM);
        mvwprintw(viewWin, viewH - 2, 2, "%s",
                  utf8_safe_truncate("[q/Esc/F/F7] Close  -  Full-screen aspect-fit", viewW - 4)
                      .c_str());
        wattroff(viewWin, A_DIM);
        if (imageBase64.empty()) {
          wattron(viewWin, COLOR_PAIR(8));
          mvwprintw(viewWin, 4, 3, "[Image Preview Unavailable]");
          wattroff(viewWin, COLOR_PAIR(8));
          wrefresh(viewWin);
        } else {
          const int boxW = viewW - 4;
          const int boxH = contentRows;
          int columns = std::max(1, (imageWidth + 9) / 10);
          int imageRows = std::max(1, (imageHeight + 19) / 20);
          columns = std::min(columns, boxW);
          imageRows = std::min(imageRows, boxH);
          const int offsetX = std::max(0, (boxW - columns) / 2);
          const int offsetY = std::max(0, (boxH - imageRows) / 2);
          wrefresh(viewWin);
          sendKittyGraphics(imageBase64, 3 + offsetY, 3 + offsetX, columns, imageRows, 2);
          std::cout << std::flush;
          lastWasDirectRender = true;
          lastDrawnPath = previewKey;
        }
      } else {
        if (layoutDirty) {
          size_t topSourceLine = 0;
          if (!rows.empty() && scroll >= 0 && scroll < static_cast<int>(rows.size()))
            topSourceLine = rows[scroll].sourceLine;
          const int gutter = showLineNumbers ? decimalDigits(viewerLines.size()) + 2 : 0;
          const int textWidth = std::max(1, viewW - 4 - gutter);
          rows = buildTextViewerRows(viewerLines, textWidth, wrapLines);
          if (topSourceLine > 0) {
            for (size_t i = 0; i < rows.size(); ++i) {
              if (rows[i].sourceLine >= topSourceLine) {
                scroll = static_cast<int>(i);
                break;
              }
            }
          }
          layoutDirty = false;
        }
        scroll = clampTextViewerScroll(scroll, static_cast<int>(rows.size()), contentRows);
        drawFrame(subtitle);

        const int digits = decimalDigits(viewerLines.size());
        const int gutter = showLineNumbers ? digits + 2 : 0;
        const int textWidth = std::max(1, viewW - 4 - gutter);
        for (int row = 0; row < contentRows; ++row) {
          const int index = scroll + row;
          if (index >= static_cast<int>(rows.size()))
            break;
          const auto& viewerRow = rows[index];
          const int y = 3 + row;
          if (showLineNumbers) {
            wattron(viewWin, A_DIM);
            if (!viewerRow.continuation)
              mvwprintw(viewWin, y, 2, "%*zu ", digits, viewerRow.sourceLine + 1);
            wattroff(viewWin, A_DIM);
          }
          wprintw_ansi(viewWin, y, 2 + gutter, viewerRow.text, textWidth);
        }
        if (rows.empty()) {
          wattron(viewWin, A_ITALIC | A_DIM);
          mvwprintw(viewWin, 4, 3, "(no preview content)");
          wattroff(viewWin, A_ITALIC | A_DIM);
        }

        wattron(viewWin, A_DIM);
        const std::string controls = "[q/F/F7] Close [j/k] Scroll [PgUp/Dn] Page [n] Numbers:" +
                                     std::string(showLineNumbers ? "on" : "off") +
                                     " [w] Wrap:" + (wrapLines ? "on" : "off");
        mvwprintw(viewWin, viewH - 2, 2, "%s", utf8_safe_truncate(controls, viewW - 4).c_str());
        if (!rows.empty()) {
          const std::string position =
              std::to_string(scroll + 1) + "-" +
              std::to_string(std::min(static_cast<int>(rows.size()), scroll + contentRows)) + "/" +
              std::to_string(rows.size());
          if (viewW > 90)
            mvwprintw(viewWin, 0, viewW - static_cast<int>(position.size()) - 2, "%s",
                      position.c_str());
        }
        wattroff(viewWin, A_DIM);
        wrefresh(viewWin);
      }
      needsRedraw = false;
    }

    const int ch = wgetch(viewWin);
    if (ch == ERR)
      continue;
    if (ch == 'q' || ch == 27 || ch == 'F' || ch == KEY_F(7)) {
      closeViewer = true;
      continue;
    }
    if (ch == KEY_RESIZE) {
      int resizedH = 0;
      int resizedW = 0;
      getmaxyx(stdscr, resizedH, resizedW);
      if (resizedH < 8 || resizedW < 30) {
        closeViewer = true;
        continue;
      }
      clearDirectRender();
      viewH = resizedH;
      viewW = resizedW;
      contentRows = viewH - 5;
      wresize(viewWin, viewH, viewW);
      if (needsAsyncLoad) {
        ready = false;
        startAsyncPreview(previewKey, previewType, viewH - 4, viewW - 4, overrideCommand, true);
      }
      layoutDirty = true;
      needsRedraw = true;
      continue;
    }
    if (!ready || isImage)
      continue;

    const int page = std::max(1, contentRows);
    const int halfPage = std::max(1, page / 2);
    switch (ch) {
    case 'j':
    case KEY_DOWN:
      ++scroll;
      break;
    case 'k':
    case KEY_UP:
      --scroll;
      break;
    case KEY_NPAGE:
    case ' ':
      scroll += page;
      break;
    case KEY_PPAGE:
      scroll -= page;
      break;
    case 4: // Ctrl+D
      scroll += halfPage;
      break;
    case 21: // Ctrl+U
      scroll -= halfPage;
      break;
    case 'g':
    case KEY_HOME:
      scroll = 0;
      break;
    case 'G':
    case KEY_END:
      scroll = static_cast<int>(rows.size());
      break;
    case 'n':
      showLineNumbers = !showLineNumbers;
      layoutDirty = true;
      break;
    case 'w':
      wrapLines = !wrapLines;
      layoutDirty = true;
      break;
    default:
      continue;
    }
    scroll = clampTextViewerScroll(scroll, static_cast<int>(rows.size()), contentRows);
    needsRedraw = true;
  }

  delwin(viewWin);
  clearDirectRender();
  if (needsAsyncLoad && restoreSidePreview) {
    int sideH = 0;
    int sideW = 0;
    getmaxyx(winPreview, sideH, sideW);
    const int sideContentStart = isArchiveMode ? 3 : getPreviewContentStartLine();
    startAsyncPreview(previewKey, previewType, std::max(1, sideH - sideContentStart - 1),
                      std::max(1, sideW), overrideCommand);
  }
  updateLayout();
}
