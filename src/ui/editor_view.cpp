#include "app.hpp"
#include "fonts.hpp"

void App::applyView(Doc &d) {
  d.editor->textfont(font);
  d.editor->textsize(fontSize);
  d.editor->linenumber_font(font);
  d.editor->linenumber_size(fontSize);
  d.editor->applyColors(styles, STYLE_COUNT);
  colorTextDisplay(*d.editor);
  updateLineNumberWidth(d);
  d.editor->wrap_mode(wrap ? Fl_Text_Display::WRAP_AT_BOUNDS : Fl_Text_Display::WRAP_NONE, 0);
  d.editor->recalc();
}

void App::updateLineNumberWidth(Doc &d) {
  int digits = std::max(3, static_cast<int>(std::to_string(d.lineCount).size()));
  fl_font(font, fontSize);
  int width = static_cast<int>(fl_width("9") * digits) + 30;
  if (d.editor->linenumber_width() != width) d.editor->linenumber_width(width);
}

void App::setFontSize(int size) {
  fontSize = std::max(8, std::min(48, size));
  settings.fontSize = fontSize;
  buildStyles();
  for (auto &d : docs) {
    applyView(*d);
    d->editor->show_insert_position();
  }
}

void App::applyFontPreferences() {
  installUiFont(resolveFont(settings.uiFont, FontRole::Interface, activeLocale));
  font = resolveFont(settings.font, FontRole::Code, activeLocale).faces[0];
  setFontSize(settings.fontSize);
  if (win) Fl::redraw();
}

void App::savePreferences() {
  std::string issue;
  if (!settings.savePreferences(issue)) error(tr("Cannot save preferences"), issue);
}

void App::saveSettings() {
  settings.width = win->w();
  settings.height = win->h();
  settings.treeWidth = body->treeW;
  settings.panelHeight = body->panelH;
  settings.panelCollapsed = body->bottom != BottomPane::Problems;
  settings.workspace = workspace;
  settings.compilationDirectory = customCompilationDirectory ? compilationDirectory : fs::path{};
  std::string issue;
  if (!settings.save(issue)) error(tr("Cannot save preferences"), issue);
}

void App::highlight(Doc &d, bool redisplay) {
  std::string st = d.baseStyles;
  st.resize(static_cast<size_t>(d.text->length()), Plain);

  for (const Diag &g : d.diags) {
    if (!g.file.empty() || g.line < 1 || g.level == Level::Note) continue;
    int a = d.text->skip_lines(0, g.line - 1);
    int b = std::min(d.text->line_end(a) + 1, static_cast<int>(st.size()));
    const auto bank = g.level == Level::Error ? DiagnosticStyle::Error : DiagnosticStyle::Warning;
    for (int i = a; i < b; ++i) {
      if (st[i] < withDiagnostic(Plain, DiagnosticStyle::Error) ||
          st[i] >= withDiagnostic(Plain, DiagnosticStyle::Warning))
        st[i] = withDiagnostic(static_cast<char>(Plain + (st[i] - Plain) % STYLE_BASE), bank);
    }
  }

  char *o = d.style->text();
  std::string old = o;
  free(o);
  if (old == st) return;
  size_t lo = 0, n = std::min(old.size(), st.size());
  while (lo < n && old[lo] == st[lo]) ++lo;
  size_t tail = 0;
  while (tail < n - lo && old[old.size() - 1 - tail] == st[st.size() - 1 - tail]) ++tail;
  d.style->replace(static_cast<int>(lo), static_cast<int>(old.size() - tail),
                    st.substr(lo, st.size() - tail - lo).c_str());
  d.editor->refreshProjection();
  int a = static_cast<int>(lo), b = static_cast<int>(st.size() - tail);
  if (redisplay) {
    d.editor->redraw();
  } else {
    d.style->select(a, b);
  }
}

namespace {
Fl_Color diagnosticInk(Level level) {
  return level == Level::Error ? fl_rgb_color(200, 0, 0) : fl_rgb_color(190, 120, 0);
}

bool navigationKey(int key) {
  return (key >= FL_Home && key <= FL_End) || key == FL_Escape ||
         key == FL_Control_L || key == FL_Control_R || key == FL_Shift_L || key == FL_Shift_R ||
         key == FL_Alt_L || key == FL_Alt_R || key == FL_Meta_L || key == FL_Meta_R;
}
}

int Editor::handle(int event) {
  if (event == FL_MOUSEWHEEL) {
    if (!Fl::event_inside(this)) return 0;
    if (!hoverMessage.empty()) {
      hoverMessage.clear();
      tooltip(nullptr);
      Fl_Tooltip::exit(this);
    }
    Fl_Text_Editor::handle(event);
    return 1;
  }
  if (event == FL_KEYBOARD && appKey()) return 1;
  if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE && linenumber_width() &&
      Fl::event_inside(x() + Fl::box_dx(box()), text_area.y, linenumber_width(), text_area.h)) {
    const int row = (Fl::event_y() - text_area.y) / std::max(1, mMaxsize);
    if (row < mNVisibleLines && mLineStarts[row] >= 0) {
      const auto pos = fromView(mLineStarts[row]);
      const auto line = doc.text->line_start(pos);
      if (Fl::event_x() < x() + 15) {
        if (!doc.path.empty())
          App::instance->toggleBreakpoint(doc, doc.text->count_lines(0, line) + 1);
      } else if (Fl::event_x() >= x() + linenumber_width() - 12) {
        toggleFold(line);
      } else {
        selectSource(line, line);
      }
      take_focus();
      statusChanged();
      return 1;
    }
  }
  if (!hidden.empty()) {
    const bool pointerEdit = event == FL_PUSH &&
        (Fl::event_button() == FL_MIDDLE_MOUSE || Fl::event_button() == FL_RIGHT_MOUSE);
    const bool keyEdit = (event == FL_KEYBOARD || event == FL_SHORTCUT) && !navigationKey(Fl::event_key());
    if (pointerEdit || keyEdit || event == FL_PASTE || event == FL_DND_ENTER)
      unfoldForEdit();
  }
  const int result = Fl_Text_Editor::handle(event);
  if (event == FL_ENTER || event == FL_MOVE) updateHover();
  if (event == FL_KEYBOARD || event == FL_PUSH || event == FL_DRAG || event == FL_RELEASE || event == FL_PASTE) {
    statusChanged();
    if (decoratedCursor != insert_position()) redraw();
  }
  return result;
}

void Editor::updateHover() {
  std::string message;
  if (Fl::event_inside(x() + Fl::box_dx(box()), text_area.y, linenumber_width(), text_area.h)) {
    const int row = (Fl::event_y() - text_area.y) / std::max(1, mMaxsize);
    if (row < mNVisibleLines && mLineStarts[row] >= 0) {
      if (Fl::event_x() < x() + 15 && !doc.path.empty()) message = tr("Toggle Breakpoint");
      else if (Fl::event_x() >= x() + linenumber_width() - 12 && canFold(fromView(mLineStarts[row])))
        message = tr("Toggle Code Fold");
    }
  } else if (Fl::event_inside(text_area.x, text_area.y, text_area.w, text_area.h)) {
    const int pos = fromView(xy_to_position(Fl::event_x(), Fl::event_y()));
    for (const auto &diag : doc.diags) {
      if (diag.begin < 0 || !diag.file.empty()) continue;
      if (pos >= diag.begin && pos < std::max(diag.begin + 1, diag.end)) {
        message = diag.message;
        break;
      }
    }
  }
  if (message == hoverMessage) return;
  hoverMessage = std::move(message);
  tooltip(nullptr);
  Fl_Tooltip::exit(this);
  if (!hoverMessage.empty()) {
    copy_tooltip(hoverMessage.c_str());
    Fl_Tooltip::enter(this);
  }
}

void Editor::draw() {
  auto *styles = hidden.empty() ? doc.style : projectionStyles.get();
  const int cursor = insert_position();
  decoratedCursor = cursor;
  const int line = buffer()->line_start(cursor);
  const int end = std::min(buffer()->line_end(line) + 1, buffer()->length());
  // Give FLTK the background while it draws glyphs, selection and the cursor.
  // Restore the canonical syntax/diagnostic styles before returning.
  std::unique_ptr<char, decltype(&std::free)> original(nullptr, std::free);
  if (end > line && end - line <= 16384 && end <= styles->length()) {
    original.reset(styles->text_range(line, end));
    std::string painted(original.get());
    for (char &style : painted)
      if (style < Plain + STYLE_BASE) style += 3 * STYLE_BASE;
    styles->replace(line, end, painted.c_str());
  }
  Fl_Text_Editor::draw();
  if (original) styles->replace(line, end, original.get());
  drawDecorations();
}

void Editor::drawDecorations() {
  const int height = std::max(1, mMaxsize);
  const int lineStart = buffer()->line_start(insert_position());
  const auto guide = fl_color_average(linenumber_fgcolor(), color(), 0.17f);
  const auto breakpoints = editorBreakpoints(this);
  const int gutterRight = x() + Fl::box_dx(box()) + linenumber_width();
  const int before = fromView(buffer()->line_start(mFirstChar));
  int sourceLine = hidden.empty() ? get_absolute_top_line_number() - 1
                                  : doc.text->count_lines(0, before);
  int previousLine = -1;
  fl_push_clip(x() + Fl::box_dx(box()), text_area.y, text_area.x + text_area.w - x(), text_area.h);
  for (int row = 0; row < mNVisibleLines && mLineStarts[row] >= 0; ++row) {
    const int start = mLineStarts[row], top = text_area.y + row * height;
    const int viewLine = buffer()->line_start(start);
    const int source = fromView(start);
    const bool firstRow = viewLine == start;
    if (row == 0) ++sourceLine;
    else if (firstRow) sourceLine += hidden.empty() ? 1 : doc.text->count_lines(previousLine, source);
    previousLine = source;
    if (viewLine == lineStart && linenumber_width()) {
      fl_rectf(x() + Fl::box_dx(box()), top, gutterRight - x() - Fl::box_dx(box()), height,
               fl_color_average(selection_color(), linenumber_bgcolor(), 0.32f));
    }
    if (firstRow) {
      if (linenumber_width()) {
        fl_font(linenumber_font(), linenumber_size());
        fl_color(linenumber_fgcolor());
        const auto label = std::to_string(sourceLine);
        fl_draw(label.c_str(), x() + 16, top, std::max(1, gutterRight - x() - 29), height,
                FL_ALIGN_RIGHT | FL_ALIGN_CLIP);
      }
      if (std::find(breakpoints.begin(), breakpoints.end(), sourceLine) != breakpoints.end()) {
        fl_color(fl_rgb_color(173, 43, 62));
        fl_pie(x() + 6, top + (height - 8) / 2, 8, 8, 0, 360);
      }
      if (const auto *fold = foldAt(source)) {
        fl_color(linenumber_fgcolor());
        fl_draw_symbol(collapsed.contains(fold->header) ? "@>" : "@2>",
                       gutterRight - 9, top + (height - 7) / 2, 7, 7, linenumber_fgcolor());
      }
    }

    fl_push_clip(text_area.x, top, text_area.w, height);
    if (firstRow) {
      fl_font(textfont(), textsize());
      const int tab = buffer()->tab_distance();
      for (int at = start, columns = 0; at < buffer()->length() && columns < 200; ++at) {
        const char ch = buffer()->byte_at(at);
        if (ch != ' ' && ch != '\t') break;
        columns += ch == '\t' ? tab - columns % tab : 1;
        if (columns % tab == 0) {
          const int X = text_area.x - mHorizOffset + static_cast<int>(fl_width(" ") * columns) - 2;
          fl_color(guide);
          fl_line(X, top, X, top + height - 1);
        }
      }
    }
    const int finish = start + vline_length(row);
    const int right = text_area.x - mHorizOffset + measure_vline(row);
    if (start == lineStart && finish == start && styleTable)
      fl_rectf(text_area.x + 2, top, std::max(0, text_area.w - 2), height,
               styleTable[3 * STYLE_BASE].bgcolor);
    const auto pixel = [&](int pos) {
      int X = 0, Y = 0;
      if (position_to_xy(pos, &X, &Y) && Y == top) return X;
      return right;
    };
    const int last = fromView(finish);
    for (const auto &diag : doc.diags) {
      if (diag.begin < 0 || diag.level == Level::Note || !diag.file.empty() || diag.begin > last ||
          std::max(diag.begin + 1, diag.end) <= source) continue;
      const int left = std::max(text_area.x, pixel(toView(std::max(source, diag.begin))));
      const int limit = std::min(text_area.x + text_area.w,
                                std::max(left + 4, pixel(toView(std::min(last, diag.end)))));
      fl_color(diagnosticInk(diag.level));
      for (int X = left, Y = top + height - 3; X < limit; X += 4) {
        fl_line(X, Y, std::min(X + 2, limit), Y + 1);
        if (X + 2 < limit) fl_line(X + 2, Y + 1, std::min(X + 4, limit), Y);
      }
    }
    fl_pop_clip();
  }
  if (doc.structureRev == doc.rev) {
    const auto &brackets = doc.structure.brackets;
    const auto match = [&](int pos) {
      return std::lower_bound(brackets.begin(), brackets.end(), std::pair{pos, 0});
    };
    auto it = match(sourceCursor());
    if (it == brackets.end() || it->first != sourceCursor()) it = match(sourceCursor() - 1);
    if (it != brackets.end() && (it->first == sourceCursor() || it->first == sourceCursor() - 1)) {
      fl_push_clip(text_area.x, text_area.y, text_area.w, text_area.h);
      for (const int pos : {it->first, it->second}) {
        int X = 0, Y = 0;
        if (isHidden(pos) || !position_to_xy(toView(pos), &X, &Y)) continue;
        fl_font(textfont(), textsize());
        fl_rect(X, Y, std::max(4, static_cast<int>(fl_width("}"))), height,
                fl_color_average(linenumber_fgcolor(), color(), 0.5f));
      }
      fl_pop_clip();
    }
  }
  fl_pop_clip();
}

void App::modifiedCb(int pos, int inserted, int deleted, int, const char *removed, void *data) {
  if (inserted == 0 && deleted == 0) return;
  Doc &d = *static_cast<Doc *>(data);
  App &app = *instance;
  const int insertedLines = d.text->count_lines(pos, pos + inserted);
  const int removedLines = removed ? static_cast<int>(std::count(removed, removed + deleted, '\n')) : 0;
  d.lineCount += insertedLines - removedLines;
  if (!d.path.empty() && insertedLines != removedLines) {
    if (app.debugCoordinatesInUse()) app.editedDebugSources.insert(d.path);
    if (!app.breakpoints.empty()) {
      const int first = d.text->count_lines(0, pos) + 1;
      debug::moveBreakpointsForEdit(app.breakpoints, d.path, first, removedLines, insertedLines,
                                    d.text->line_start(pos) == pos);
      d.editor->redraw();
    }
  }
  d.style->unselect();
  // Keep old colors aligned until the background worker refreshes them.
  d.style->replace(pos, pos + deleted, std::string(static_cast<size_t>(inserted), Plain).c_str());
  if (!d.baseStyles.empty())
    d.baseStyles.replace(static_cast<size_t>(pos), static_cast<size_t>(deleted),
                         static_cast<size_t>(inserted), Plain);
  bool was = d.modified;
  d.modified = true;
  if (d.text->length() == static_cast<int>(d.saved.size())) {
    d.modified = d.saved != d.content();
  }
  ++d.rev;
  if (!d.diags.empty()) {
    d.diags.clear();
    app.highlight(d, false);
    app.refreshProblems();
  }
  d.analysisStatus = AnalysisStatus::Pending;
  app.updateLineNumberWidth(d);
  if (was != d.modified) app.updateLabels();
  app.scheduleCheck();
  app.updateStatus();
}

