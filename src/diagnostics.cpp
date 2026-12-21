#include "app.hpp"

void App::checkTimer(void *p) { static_cast<App *>(p)->runCheck(); }

void App::scheduleCheck() {
  checker.cancel(); // results for old content are void immediately
  Fl::remove_timeout(checkTimer, this);
  Fl::add_timeout(0.8, checkTimer, this);
}

void App::runCheck() {
  Fl::remove_timeout(checkTimer, this);
  Doc *d = current();
  if (!d) return;
  if (!isCFile(d->path)) {
    d->diags.clear();
    d->checkNote = "Not a C file; syntax check skipped";
    d->checkedRev = d->rev;
    refreshProblems();
    return;
  }
  fs::path compiler = findProgram("gcc");
  if (compiler.empty()) compiler = findProgram("clang");
  if (compiler.empty()) {
    d->diags.clear();
    d->checkNote = "gcc/clang not found; install one and add it to PATH (editing still works)";
    d->checkedRev = d->rev;
    highlight(*d, true);
    refreshProblems();
    return;
  }
  CheckJob job;
  job.docId = d->id;
  job.rev = d->rev;
  job.compiler = compiler;
  job.dir = d->path.empty() ? workspace : d->path.parent_path();
  char *t = d->text->text();
  job.source = t;
  free(t);
  d->checkNote = "Checking...";
  checker.submit(std::move(job));
  updateStatus();
}

void App::resultsReady(void *) {
  App &app = *instance;
  for (CheckResult &r : app.checker.take()) {
    Doc *d = app.byId(r.docId);
    if (!d || r.gen != app.checker.latest || r.rev != d->rev) continue;
    d->diags = std::move(r.diags);
    d->checkNote = r.failure;
    d->checkedRev = d->rev;
    app.highlight(*d, true);
    if (d == app.current()) app.refreshProblems();
  }
}

void App::refreshProblems() {
  Fl_Hold_Browser *b = body->problems;
  b->clear();
  shown.clear();
  Doc *d = current();
  b->add("@b@.Severity\t@b@.Line\t@b@.Col\t@b@.Message");
  int errors = 0, warnings = 0;
  if (d) {
    if (!d->checkNote.empty() && d->checkNote != "Checking...")
      b->add(("@.Info\t\t\t@." + d->checkNote).c_str());
    else
      for (const Diag &g : d->diags) {
        const char *level = g.level == Level::Error ? "Error" : g.level == Level::Warning ? "Warning" : "Note";
        int color = g.level == Level::Error ? FL_RED : g.level == Level::Warning ? fl_rgb_color(150, 90, 0) : FL_FOREGROUND_COLOR;
        std::string msg = g.message;
        std::replace(msg.begin(), msg.end(), '\t', ' ');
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
  std::string title = std::string(body->collapsed ? "[+]" : "[-]") + " Problems (errors: " +
                      std::to_string(errors) + ", warnings: " + std::to_string(warnings) + ")";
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
  body->collapsed = !body->collapsed;
  setToggle(CMD_PANEL, !body->collapsed);
  body->layout();
  refreshProblems();
}

void App::updateStatus() {
  Doc *d = current();
  if (!d) {
    stPos->copy_label("Ln -, Col -");
    stEnc->copy_label("UTF-8");
    stMod->copy_label("-");
    stCheck->copy_label(escLabel("Workspace: " + u8(workspace)).c_str());
  } else {
    // the cursor may be out of range during a modify callback, so clamp it
    int pos = std::max(0, std::min(d->editor->insert_position(), d->text->length()));
    pos = d->text->utf8_align(pos);
    int start = d->text->line_start(pos);
    int line = d->text->count_lines(0, start) + 1, col = 1;
    for (int p = start; p < pos; p = d->text->next_char(p)) ++col;
    stPos->copy_label(("Ln " + std::to_string(line) + ", Col " + std::to_string(col)).c_str());
    std::string enc = d->bom ? "UTF-8 BOM" : "UTF-8";
    enc += d->mixed ? " | Mixed EOL" : d->crlf ? " | CRLF" : " | LF";
    stEnc->copy_label(enc.c_str());
    stMod->copy_label(d->modified ? "Modified" : "Unmodified");
    std::string check;
    if (d->checkNote == "Checking...") check = d->checkNote;
    else if (d->checkedRev != d->rev) check = "Check pending...";
    else if (!d->checkNote.empty()) check = d->checkNote;
    else {
      int e = 0, w = 0;
      for (const Diag &g : d->diags) {
        e += g.level == Level::Error;
        w += g.level == Level::Warning;
      }
      check = e || w ? "Errors: " + std::to_string(e) + ", warnings: " + std::to_string(w) : "No problems";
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
  std::string title = c ? c->name() + (c->modified ? " *" : "") + " - C Editor" : "C Editor";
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

