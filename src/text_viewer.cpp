#include "text_viewer.h"

#include <algorithm>

namespace {

size_t utf8CodepointSize(unsigned char first) {
  if ((first & 0x80) == 0)
    return 1;
  if ((first & 0xE0) == 0xC0)
    return 2;
  if ((first & 0xF0) == 0xE0)
    return 3;
  if ((first & 0xF8) == 0xF0)
    return 4;
  return 1; // Invalid leading byte: preserve it as one opaque character.
}

// Returns the byte after an ANSI escape sequence, or `pos` when the bytes at
// `pos` do not begin one. This is intentionally a scanner, not an interpreter.
size_t ansiSequenceEnd(const std::string& text, size_t pos) {
  if (pos + 1 >= text.size() || text[pos] != '\x1b')
    return pos;
  const char kind = text[pos + 1];
  if (kind == '[') { // Control Sequence Introducer
    size_t i = pos + 2;
    while (i < text.size()) {
      const unsigned char c = static_cast<unsigned char>(text[i++]);
      if (c >= 0x40 && c <= 0x7E)
        return i;
    }
    return text.size();
  }
  if (kind == ']') { // Operating System Command (BEL or ST terminated)
    size_t i = pos + 2;
    while (i < text.size()) {
      if (text[i] == '\a')
        return i + 1;
      if (text[i] == '\x1b' && i + 1 < text.size() && text[i + 1] == '\\')
        return i + 2;
      ++i;
    }
    return text.size();
  }
  return pos;
}

bool isSgrSequence(const std::string& text, size_t begin, size_t end) {
  return end > begin + 2 && text[begin + 1] == '[' && text[end - 1] == 'm';
}

bool isSgrReset(const std::string& text, size_t begin, size_t end) {
  const std::string body = text.substr(begin + 2, end - begin - 3);
  return body.empty() || body == "0" || body == "00";
}

std::vector<std::string> wrapLine(const std::string& line, int width) {
  std::vector<std::string> chunks;
  std::string current;
  std::string activeSgr;
  int columns = 0;
  size_t pos = 0;

  auto finishChunk = [&]() {
    chunks.push_back(current);
    current = activeSgr;
    columns = 0;
  };

  while (pos < line.size()) {
    const size_t escapeEnd = ansiSequenceEnd(line, pos);
    if (escapeEnd != pos) {
      current.append(line, pos, escapeEnd - pos);
      if (isSgrSequence(line, pos, escapeEnd)) {
        if (isSgrReset(line, pos, escapeEnd))
          activeSgr.clear();
        else
          activeSgr.append(line, pos, escapeEnd - pos);
      }
      pos = escapeEnd;
      continue;
    }

    const size_t characterSize = std::min(utf8CodepointSize(line[pos]), line.size() - pos);
    if (columns >= width)
      finishChunk();
    current.append(line, pos, characterSize);
    ++columns;
    pos += characterSize;
  }
  chunks.push_back(current);
  return chunks;
}

} // namespace

std::vector<TextViewerRow> buildTextViewerRows(const std::vector<std::string>& lines,
                                               int visibleWidth, bool wrap) {
  std::vector<TextViewerRow> rows;
  if (visibleWidth <= 0)
    return rows;

  for (size_t sourceLine = 0; sourceLine < lines.size(); ++sourceLine) {
    if (!wrap) {
      rows.push_back({sourceLine, false, lines[sourceLine]});
      continue;
    }
    const auto chunks = wrapLine(lines[sourceLine], visibleWidth);
    for (size_t chunk = 0; chunk < chunks.size(); ++chunk)
      rows.push_back({sourceLine, chunk > 0, chunks[chunk]});
  }
  return rows;
}

int clampTextViewerScroll(int offset, int totalRows, int viewportRows) {
  if (totalRows <= 0 || viewportRows <= 0)
    return 0;
  const int maximum = std::max(0, totalRows - viewportRows);
  return std::max(0, std::min(offset, maximum));
}

int decimalDigits(size_t value) {
  int digits = 1;
  while (value >= 10) {
    value /= 10;
    ++digits;
  }
  return digits;
}
