#include "app.hpp"

Editor::~Editor() {
  buffer(nullptr);
}

int Editor::fromView(int pos) const {
  const auto after = std::upper_bound(hidden.begin(), hidden.end(), pos, [](int offset, const Hidden &span) {
    return offset < span.first - span.removedBefore;
  });
  if (after == hidden.begin()) return pos;
  const auto &span = *std::prev(after);
  return pos + span.removedBefore + span.last - span.first;
}

int Editor::toView(int pos) const {
  const auto after = std::upper_bound(hidden.begin(), hidden.end(), pos, [](int offset, const Hidden &span) {
    return offset < span.first;
  });
  if (after == hidden.begin()) return pos;
  const auto &span = *std::prev(after);
  if (pos < span.last) return span.first - span.removedBefore - 1;
  return pos - (span.removedBefore + span.last - span.first);
}

bool Editor::isHidden(int pos) const {
  return fromView(toView(pos)) != pos;
}

int Editor::sourceCursor() const { return fromView(insert_position()); }

bool Editor::sourceSelection(int &first, int &last) const {
  if (!buffer()->selection_position(&first, &last)) return false;
  first = fromView(first);
  last = fromView(last);
  return true;
}

void Editor::selectSource(int first, int last) {
  // Reveal any collapsed span that intersects the destination.
  const auto before = collapsed.size();
  for (const auto &fold : doc.structure.folds)
    if (first < fold.end && last >= fold.begin) collapsed.erase(fold.header);
  if (before != collapsed.size()) rebuildProjection();
  buffer()->unselect();
  if (first < last) buffer()->select(toView(first), toView(last));
  insert_position(toView(last));
  show_insert_position();
  redraw();
}

void Editor::unfoldForEdit() {
  if (collapsed.empty()) return;
  collapsed.clear();
  rebuildProjection();
}

const FoldRegion *Editor::foldAt(int pos) const {
  if (doc.structureRev != doc.rev) return nullptr;
  const int line = doc.text->line_start(pos);
  const auto &folds = doc.structure.folds;
  const auto it = std::lower_bound(folds.begin(), folds.end(), line, [](const auto &fold, int start) {
    return fold.header < start;
  });
  return it != folds.end() && it->header == line ? &*it : nullptr;
}

bool Editor::canFold(int pos) const { return foldAt(pos) != nullptr; }

void Editor::toggleFold(int pos) {
  if (const auto *fold = foldAt(pos)) {
    if (!collapsed.erase(fold->header)) collapsed.insert(fold->header);
    rebuildProjection();
  }
}

void Editor::applyColors(const Style_Table_Entry *table, int count) {
  styleTable = table;
  styleCount = count;
  highlight_data(hidden.empty() ? doc.style : projectionStyles.get(), table, count, 0, nullptr, nullptr);
}

std::string Editor::projectText(Fl_Text_Buffer &source) const {
  const std::unique_ptr<char, decltype(&std::free)> bytes(source.text(), std::free);
  std::string result;
  result.reserve(source.length());
  int previous = 0;
  for (const auto &span : hidden) {
    result.append(bytes.get() + previous, span.first - previous);
    previous = span.last;
  }
  result.append(bytes.get() + previous, source.length() - previous);
  return result;
}

void Editor::refreshProjection() {
  if (!hidden.empty()) {
    projectionStyles->text(projectText(*doc.style).c_str());
    redraw();
  }
}

void Editor::rebuildProjection() {
  // FLTK can't hide lines in a text buffer. The projected buffers are display
  // only; returning to the source before edits preserves FLTK's undo history.
  const int cursor = sourceCursor(), top = fromView(mFirstChar), horizontal = scroll_col();
  int first = 0, last = 0;
  const bool selected = sourceSelection(first, last);
  hidden.clear();
  int removed = 0;
  for (const auto &fold : doc.structure.folds) {
    if (!collapsed.contains(fold.header)) continue;
    if (!hidden.empty() && fold.begin < hidden.back().last) continue;
    hidden.push_back({fold.begin, fold.end, removed});
    removed += fold.end - fold.begin;
  }
  highlight_data(nullptr, nullptr, 0, 0, nullptr, nullptr);
  if (hidden.empty()) {
    buffer(doc.text);
    doc.text->remove_modify_callback(App::modifiedCb, &doc);
    doc.text->add_modify_callback(App::modifiedCb, &doc);
    projection.reset();
    projectionStyles.reset();
  } else {
    auto text = std::make_unique<Fl_Text_Buffer>();
    auto styles = std::make_unique<Fl_Text_Buffer>();
    text->canUndo(0);
    styles->canUndo(0);
    text->tab_distance(doc.text->tab_distance());
    text->text(projectText(*doc.text).c_str());
    styles->text(projectText(*doc.style).c_str());
    buffer(text.get());
    projection = std::move(text);
    projectionStyles = std::move(styles);
  }
  applyColors(styleTable, styleCount);
  buffer()->unselect();
  if (selected) buffer()->select(toView(first), toView(last));
  insert_position(toView(cursor));
  scroll(1 + count_lines(0, buffer()->line_start(toView(top)), true), horizontal);
  redraw();
}
