#include "app.hpp"

void App::checkTimer(void *p) { static_cast<App *>(p)->runCheck(); }

void App::scheduleCheck() {
  Fl::remove_timeout(checkTimer, this);
  Fl::add_timeout(0.22, checkTimer, this);
}

void App::runCheck() {
  Fl::remove_timeout(checkTimer, this);
  Doc *d = current();
  if (!d) return;
  const auto language = d->language();
  if (language == SourceLanguage::None) {
    d->diags.clear();
    d->checkedRev = d->rev;
    refreshProblems();
    return;
  }
  if (d->text->length() > 2 * 1024 * 1024) {
    analysis.close(d->id);
    d->diags.clear();
    d->baseStyles.clear();
    d->checkedRev = d->rev;
    d->analysisStatus = AnalysisStatus::TooLarge;
    highlight(*d, true);
    refreshProblems();
    return;
  }
  d->analysisStatus = AnalysisStatus::Pending;
  analysis.analyze(d->snapshot());
  updateStatus();
}

void App::resultsReady(void *data) {
  auto &app = *static_cast<App *>(data);
  for (AnalysisResult &r : app.analysis.take()) {
    Doc *d = app.byId(r.id);
    if (!d || r.revision != d->rev) continue;
    if (r.hasStyles) {
      d->baseStyles = std::move(r.styles);
    } else {
      d->diags = std::move(r.diagnostics);
      d->analysisStatus = r.status;
      d->checkedRev = d->rev;
    }
    app.highlight(*d, true);
    if (!r.hasStyles && d == app.current()) app.refreshProblems();
  }
}

static const char *analysisMessage(const Doc &doc) {
  if (doc.language() == SourceLanguage::None) return tr("Not a C or C++ file");
  switch (doc.analysisStatus) {
    case AnalysisStatus::ServerUnavailable: return tr("clangd unavailable; check that it is installed and on PATH");
    case AnalysisStatus::TooLarge: return tr("Diagnostics skipped for this large file");
    default: return nullptr;
  }
}

void App::refreshProblems() {
  Fl_Hold_Browser *b = body->problems;
  b->clear();
  shown.clear();
  Doc *d = current();
  b->add(("@b@." + std::string(tr("Severity")) + "\t@b@." + tr("Line") +
          "\t@b@." + tr("Col") + "\t@b@." + tr("Message")).c_str());
  int errors = 0, warnings = 0;
  if (d) {
    if (const char *message = analysisMessage(*d))
      b->add(("@." + std::string(tr("Info")) + "\t\t\t@." + message).c_str());
    else
      for (const Diag &g : d->diags) {
        const char *level = g.level == Level::Error ? tr("Error") : g.level == Level::Warning ? tr("Warning") : tr("Note");
        int color = g.level == Level::Error ? FL_RED : g.level == Level::Warning ? fl_rgb_color(150, 90, 0) : FL_FOREGROUND_COLOR;
        std::string msg = g.message;
          std::replace(msg.begin(), msg.end(), '\t', ' ');
          std::replace(msg.begin(), msg.end(), '\n', ' ');
        if (!g.file.empty()) msg = "[" + u8(g.file.filename()) + "] " + msg;
        std::string row = "@C" + std::to_string(color) + "@." + level + "\t@." +
                          (g.line ? std::to_string(g.line) : "") + "\t@." +
                          (g.col ? std::to_string(g.col) : "") + "\t@." + msg;
        b->add(row.c_str());
        shown.push_back(g);
        if (g.level == Level::Error) ++errors;
        if (g.level == Level::Warning) ++warnings;
      }
  }
  std::string title = message("{0} Problems (errors: {1}, warnings: {2})",
      {body->collapsed ? "[+]" : "[-]", std::to_string(errors), std::to_string(warnings)});
  body->header->copy_label(title.c_str());
  body->header->redraw();
  if (d) d->editor->redraw();
  updateStatus();
}

void App::problemClicked() {
  int i = body->problems->value() - 2; // row 1 is the header
  if (i < 0 || i >= static_cast<int>(shown.size())) return;
  Diag g = shown[i];
  if (!g.file.empty() && !openFile(g.file)) return;
  Doc *d = current();
  if (!d || g.line < 1) return;
  jumpTo(*d, g.line, g.col);
}

void App::jumpTo(Doc &d, int line, int col) {
  int start = d.text->skip_lines(0, line - 1);
  int end = d.text->line_end(start);
  int pos = std::min(end, start + std::max(0, col - 1));
  pos = d.text->utf8_align(pos);
  d.text->unselect();
  d.editor->insert_position(pos);
  d.editor->show_insert_position();
  d.editor->take_focus();
  updateStatus();
}

void App::togglePanel() {
  const bool hadFocus = Fl::focus() == body->problems;
  body->collapsed = !body->collapsed;
  setToggle(CMD_PANEL, !body->collapsed);
  body->layout();
  if (hadFocus && body->collapsed) {
    if (Doc *d = current()) d->editor->take_focus();
    else body->tree->take_focus();
  }
  refreshProblems();
}

void App::updateStatus() {
  Doc *d = current();
  if (!d) {
    stPos->copy_label(tr("Ln -, Col -"));
    stEnc->copy_label("UTF-8");
    stMod->copy_label("-");
    stCheck->copy_label(escLabel(message("Workspace: {0}", {u8(workspace)})).c_str());
  } else {
    // the cursor may be out of range during a modify callback, so clamp it
    int pos = std::max(0, std::min(d->editor->insert_position(), d->text->length()));
    pos = d->text->utf8_align(pos);
    int start = d->text->line_start(pos);
    int line = d->text->count_lines(0, start) + 1, col = 1;
    for (int p = start; p < pos; p = d->text->next_char(p)) ++col;
    stPos->copy_label(message("Ln {0}, Col {1}", {std::to_string(line), std::to_string(col)}).c_str());
    std::string enc = d->bom ? "UTF-8 BOM" : "UTF-8";
    enc += d->mixed ? tr(" | Mixed EOL") : d->crlf ? " | CRLF" : " | LF";
    stEnc->copy_label(enc.c_str());
    stMod->copy_label(d->modified ? tr("Modified") : tr("Unmodified"));
    std::string check;
    if (const char *note = analysisMessage(*d)) check = note;
    else if (d->analysisStatus == AnalysisStatus::Pending || d->checkedRev != d->rev) check = tr("Checking...");
    else {
      int e = 0, w = 0;
      for (const Diag &g : d->diags) {
        e += g.level == Level::Error;
        w += g.level == Level::Warning;
      }
      check = e || w ? message("Errors: {0}, warnings: {1}", {std::to_string(e), std::to_string(w)}) : tr("No problems");
    }
    stCheck->copy_label(escLabel(check).c_str());
  }
  status->redraw();
}

void App::updateLabels() {
  std::map<std::string, int> count;
  for (auto &d : docs) ++count[d->name()];
  for (auto &d : docs) {
    std::string label = d->name();
    if (count[label] > 1 && !d->path.empty())
      label += " (" + u8(d->path.parent_path().filename()) + ")";
    if (d->modified) label += " *";
    d->page->copy_label(escLabel(label).c_str());
    d->page->copy_tooltip(d->path.empty() ? d->untitled.c_str() : u8(d->path).c_str());
    d->editor->tooltip(""); // the tooltip is meant for the tab only
  }
  body->tabs->redraw();
  Doc *c = current();
  std::string title = c ? message("{0} - cedit", {c->name() + (c->modified ? " *" : "")}) : tr("cedit");
  win->copy_label(title.c_str());
}

void App::refreshAll() {
  if (docs.empty()) {
    body->tabs->hide();
    body->welcome->show();
  } else {
    body->welcome->hide();
    body->tabs->show();
  }
  updateLabels();
  refreshProblems();
  win->redraw();
}

void App::error(const char *title, const std::string &msg) {
  fl_message_title(title);
  fl_alert("%s", escLabel(msg).c_str());
}

