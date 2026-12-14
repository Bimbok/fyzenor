#ifndef TEXT_VIEWER_H
#define TEXT_VIEWER_H

#include <cstddef>
#include <string>
#include <vector>

// One physical display row in a scrollable text viewer. sourceLine is a
// zero-based index into the original lines; continuation marks wrapped rows
// after the first, allowing line numbers to be rendered without duplication.
struct TextViewerRow {
  size_t sourceLine = 0;
  bool continuation = false;
  std::string text;
};

// Builds display rows without interpreting terminal state. UTF-8 codepoints
// and ANSI CSI/OSC sequences are handled without counting escape bytes as
// visible columns. Active SGR styling is carried into wrapped continuations.
std::vector<TextViewerRow> buildTextViewerRows(const std::vector<std::string>& lines,
                                               int visibleWidth, bool wrap);

// Largest valid top-row offset for a viewport. Empty content always returns 0.
int clampTextViewerScroll(int offset, int totalRows, int viewportRows);

int decimalDigits(size_t value);

#endif // TEXT_VIEWER_H
