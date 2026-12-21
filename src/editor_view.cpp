#include "app.hpp"
#include "font_dialog.hpp"

void App::buildStyles() {
  const Fl_Color colors[STYLE_BASE] = {
      FL_BLACK,                  fl_rgb_color(0, 40, 160),  fl_rgb_color(0, 100, 110),
      fl_rgb_color(160, 20, 20), fl_rgb_color(150, 70, 0),  fl_rgb_color(110, 30, 150),
      fl_rgb_color(120, 80, 0),  fl_rgb_color(50, 110, 50)};
  for (int i = 0; i < STYLE_COUNT; ++i) {
    int bank = i / STYLE_BASE;
    Fl_Color bg = bank == 2 ? fl_rgb_color(255, 242, 190) : fl_rgb_color(255, 218, 218);
    styles[i] = {colors[i % STYLE_BASE], font, fontSize,
                 bank ? static_cast<unsigned>(Fl_Text_Display::ATTR_BGCOLOR_EXT) : 0u, bg};
  }
}

void App::applyView(Doc &d) {
  d.editor->textfont(font);
  d.editor->textsize(fontSize);
  d.editor->linenumber_font(font);
  d.editor->linenumber_size(fontSize);
  d.editor->highlight_data(d.style, styles, STYLE_COUNT, 0, nullptr, nullptr);
  updateLineNumberWidth(d);
  d.editor->wrap_mode(wrap ? Fl_Text_Display::WRAP_AT_BOUNDS : Fl_Text_Display::WRAP_NONE, 0);
  d.editor->recalc();
}

void App::updateLineNumberWidth(Doc &d) {
  int digits = std::max(3, static_cast<int>(std::to_string(d.lineCount).size()));
  fl_font(font, fontSize);
  int width = static_cast<int>(fl_width("9") * digits) + 18;
  if (d.editor->linenumber_width() != width) d.editor->linenumber_width(width);
}

void App::setFont(Fl_Font f, int size) {
  font = f;
  fontSize = std::max(8, std::min(48, size));
  buildStyles();
  for (auto &d : docs) {
    applyView(*d);
    d->editor->show_insert_position();
  }
}

void App::chooseFont() {
  FontDialog dlg(font, fontSize);
  if (dlg.run()) setFont(dlg.chosen, static_cast<int>(dlg.size.value()));
}

void App::restoreFont() {
  if (settings.font.empty()) return;
  for (const auto &entry : FontDialog::fonts()) {
    if (entry.name != settings.font) continue;
    font = entry.id;
    return;
  }
}

void App::saveSettings() {
  settings.font = font == FL_COURIER ? "" : Fl::get_font_name(font);
  settings.fontSize = fontSize;
  settings.wrap = wrap;
  settings.width = win->w();
  settings.height = win->h();
  settings.treeWidth = body->treeW;
  settings.panelHeight = body->panelH;
  settings.panelCollapsed = body->collapsed;
  settings.workspace = workspace;
  settings.compilationDirectory = customCompilationDirectory ? compilationDirectory : fs::path{};
  std::string issue;
  if (!settings.save(issue)) error(tr("Cannot save preferences"), issue);
}

void App::highlight(Doc &d, bool redisplay) {
  std::string st = d.baseStyles;
  st.resize(static_cast<size_t>(d.text->length()), 'A');

  for (const Diag &g : d.diags) {
    if (!g.file.empty() || g.line < 1 || g.level == Level::Note) continue;
    int a = d.text->skip_lines(0, g.line - 1);
    int b = std::min(d.text->line_end(a) + 1, static_cast<int>(st.size()));
    int bank = g.level == Level::Error ? 1 : 2;
    for (int i = a; i < b; ++i) {
      int base = (st[i] - 'A') % STYLE_BASE;
      int old = (st[i] - 'A') / STYLE_BASE;
      if (old != 1) st[i] = static_cast<char>('A' + base + STYLE_BASE * bank);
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
  int a = static_cast<int>(lo), b = static_cast<int>(st.size() - tail);
  if (redisplay) {
    d.editor->redisplay_range(d.text->utf8_align(a), b);
    d.editor->redraw();
  } else {
    d.style->select(a, b);
  }
}

void App::modifiedCb(int pos, int inserted, int deleted, int, const char *removed, void *data) {
  if (inserted == 0 && deleted == 0) return;
  Doc &d = *static_cast<Doc *>(data);
  App &app = *instance;
  d.lineCount += d.text->count_lines(pos, pos + inserted);
  if (removed) d.lineCount -= static_cast<int>(std::count(removed, removed + deleted, '\n'));
  d.style->unselect();
  // Keep old colors aligned until the background worker refreshes them.
  d.style->replace(pos, pos + deleted, std::string(static_cast<size_t>(inserted), 'A').c_str());
  if (!d.baseStyles.empty())
    d.baseStyles.replace(static_cast<size_t>(pos), static_cast<size_t>(deleted),
                         static_cast<size_t>(inserted), 'A');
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

