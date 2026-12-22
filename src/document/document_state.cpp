#include "document.hpp"

#include <algorithm>
#include <cstdlib>
#include <memory>

std::string Doc::content() const {
  std::unique_ptr<char, decltype(&std::free)> bytes(text->text(), std::free);
  return std::string(bytes.get(), static_cast<size_t>(text->length()));
}

void Doc::markSaved(std::string content) {
  saved = std::move(content);
  modified = false;
  savedDifference = -1;
}

// Line number of a byte position. Only an edit strictly before the cached
// position can change its line, so counting continues from there.
int Doc::lineAt(int position) {
  if (position >= countedLineStart)
    countedLine += text->count_lines(countedLineStart, position);
  else
    countedLine -= text->count_lines(position, countedLineStart);
  countedLineStart = position;
  return countedLine;
}

// Called after each buffer replacement; keeps the modified flag exact.
void Doc::textEdited(int pos, int inserted, int deleted) {
  if (pos < countedLineStart) {
    countedLineStart = 0;
    countedLine = 1;
  }
  const int length = text->length();
  if (static_cast<size_t>(length) != saved.size()) {
    savedDifference = -1;
    modified = true;
    return;
  }
  if (savedDifference >= 0 && inserted == deleted &&
      (savedDifference < pos || savedDifference >= pos + inserted))
    return;
  if (inserted && text->byte_at(pos) != saved[static_cast<size_t>(pos)]) {
    savedDifference = pos;
    modified = true;
    return;
  }
  // A clean buffer has no changes outside this replacement. A dirty buffer
  // with no known difference needs an exact comparison to recognize undo.
  const int first = modified ? 0 : pos;
  const int end = modified ? length : pos + inserted;
  std::unique_ptr<char, decltype(&std::free)> bytes(text->text_range(first, end), std::free);
  const auto [difference, ignored] = std::mismatch(saved.begin() + first, saved.begin() + end, bytes.get());
  modified = difference != saved.begin() + end;
  savedDifference = modified ? static_cast<int>(difference - saved.begin()) : -1;
}
