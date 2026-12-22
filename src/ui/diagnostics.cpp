#include "app.hpp"
#include "document_tabs.hpp"
#include "icons.hpp"
#include "breadcrumb.hpp"

#include <FL/Fl_Menu_Button.H>

namespace {
const char *severityLabel(Level level) {
  return level == Level::Error ? tr("Error") : level == Level::Warning ? tr("Warning") : tr("Note");
}
}

int DiagnosticBrowser::pointerRow() {
  int X, Y, W, H;
  bbox(X, Y, W, H);
  if (!Fl::event_inside(X, Y, W, H)) return 0;
  auto *item = find_item(Fl::event_y());
  return item ? lineno(item) : 0;
}

int DiagnosticBrowser::handle(int event) {
  if (event == FL_PUSH && Fl::event_button() == FL_RIGHT_MOUSE) {
    if (const int row = pointerRow(); row > 1 && onContext) onContext(row, true);
    return 1;
  }
  if (event == FL_KEYBOARD && (Fl::event_key() == FL_Menu ||
      (Fl::event_key() == FL_F + 10 && Fl::event_state(FL_SHIFT | FL_CTRL | FL_ALT | FL_META) == FL_SHIFT))) {
    if (!appKey() && onContext) onContext(value(), false);
    return 1;
  }
  return Problems::handle(event);
}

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
    if (r.definition) {
      app.definitionReady(r, *d);
      continue;
    }
    if (r.hasStyles) {
      d->baseStyles = std::move(r.styles);
      d->structure = std::move(r.structure);
      d->structureRev = r.revision;
    } else {
      d->diags = std::move(r.diagnostics);
      d->analysisStatus = r.status;
      d->checkedRev = d->rev;
    }
    app.highlight(*d, true);
    d->editor->redraw();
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
  auto *b = body->problems;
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
        const char *level = severityLabel(g.level);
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

const Diag *App::problemAt(int row) const {
  const int index = row - 2; // row 1 is the header
  return index >= 0 && index < static_cast<int>(shown.size()) ? &shown[index] : nullptr;
}

void App::problemClicked() {
  const auto *selected = problemAt(body->problems->value());
  if (!selected || selected->line < 1) return;
  const Diag g = *selected;
  if (!g.file.empty() && !openFile(g.file)) return;
  auto *d = current();
  if (!d) return;
  int pos = g.begin;
  if (!g.file.empty() || pos < 0) {
    pos = d->text->skip_lines(0, g.line - 1);
    const int end = d->text->line_end(pos);
    for (int col = 1; col < g.col && pos < end; ++col) pos = d->text->next_char(pos);
  }
  d->editor->selectSource(pos, pos);
  d->editor->take_focus();
  updateStatus();
}

std::string App::selectedProblemText() {
  auto *browser = body->problems;
  const auto *diagnostic = problemAt(browser->value());
  const auto *doc = current();
  if (!browser->visible_r() || !doc || !diagnostic) return {};
  std::string location = diagnostic->file.empty()
                           ? (doc->path.empty() ? doc->name() : u8(doc->path))
                           : u8(diagnostic->file);
  if (diagnostic->line > 0) {
    location += ':' + std::to_string(diagnostic->line);
    if (diagnostic->col > 0) location += ':' + std::to_string(diagnostic->col);
  }
  return location + ": " + severityLabel(diagnostic->level) + '\n' + diagnostic->message;
}

void App::problemMenu(int row, bool pointer) {
  if (!problemAt(row)) return;
  auto *browser = body->problems;
  browser->value(row);
  browser->take_focus();
  // The popup runs an event loop; diagnostics may be replaced while it is open.
  auto text = selectedProblemText();
  if (text.empty()) return;

  auto *group = Fl_Group::current();
  Fl_Group::current(nullptr);
  Fl_Menu_Button popup(0, 0, 0, 0);
  Fl_Group::current(group);
  popup.color(uiColor(MenuBg));
  popup.selection_color(browser->selection_color());
  for (const auto &spec : commandSpecs()) {
    if (spec.command != CMD_COPY_PROBLEM && spec.command != CMD_PROBLEM_DETAILS) continue;
    popup.add(commandLabel(spec).c_str(), bindings.shortcut(spec.command), nullptr,
              reinterpret_cast<void *>(static_cast<intptr_t>(spec.command)));
  }
  const int x = pointer ? Fl::event_x() : browser->x() + PAD;
  const int y = pointer ? Fl::event_y() : browser->y() + PAD;
  if (const auto *picked = popup.menu()->pulldown(x, y, 0, 0, nullptr, &popup))
    command(static_cast<Cmd>(reinterpret_cast<intptr_t>(picked->user_data())), std::move(text));
}

void App::problemAction(Cmd action, const std::string &text) {
  if (action == CMD_COPY_PROBLEM) {
    Fl::copy(text.data(), static_cast<int>(text.size()), 1);
    return;
  }

  Fl_Text_Buffer buffer;
  buffer.text(text.c_str());
  Fl_Double_Window dialog(700, 360, tr("Diagnostic Details"));
  Fl_Text_Display details(12, 12, 676, 294);
  details.buffer(&buffer);
  details.wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
  details.textfont(font);
  details.textsize(fontSize);
  colorTextDisplay(details);
  Fl_Return_Button close(588, 318, 100, 30, tr("Close"));
  close.callback([](Fl_Widget *, void *data) { static_cast<Fl_Window *>(data)->hide(); }, &dialog);
  dialog.end();
  dialog.resizable(details);
  dialog.size_range(360, 200);
  dialog.set_modal();
  auto *previous = Fl::focus();
  dialog.show();
  close.take_focus();
  while (dialog.shown()) Fl::wait();
  if (previous && previous->visible_r()) previous->take_focus();
}

void App::jumpTo(Doc &d, int line, int col) {
  int start = d.text->skip_lines(0, line - 1);
  int end = d.text->line_end(start);
  int pos = start + std::min(end - start, std::max(1, col) - 1);
  pos = d.text->utf8_align(pos);
  d.editor->selectSource(pos, pos);
  d.editor->take_focus();
  updateStatus();
}

void App::togglePanel() {
  const bool hadFocus = Fl::focus() == body->problems || Fl::focus() == body->header;
  body->collapsed = body->bottom == BottomPane::Problems;
  body->bottom = body->collapsed ? BottomPane::None : BottomPane::Problems;
  setToggle(CMD_PANEL, !body->collapsed);
  setToggle(CMD_TERMINAL, false);
  body->layout();
  if (hadFocus && body->collapsed) focusEditorOrTree();
  refreshProblems();
}

void App::updateStatus() {
  const auto set = [](Fl_Box &box, const std::string &text) {
    if (!box.label() || std::string_view(box.label()) != text) {
      box.copy_label(text.c_str());
      box.redraw();
    }
  };
  Doc *d = current();
  if (!d) {
    set(*stPos, tr("Ln -, Col -"));
    set(*stEnc, "UTF-8");
    set(*stMod, "-");
    set(*stCheck, escLabel(message("Workspace: {0}", {u8(workspace)})));
  } else {
    // the cursor may be out of range during a modify callback, so clamp it
    int pos = std::clamp(d->editor->sourceCursor(), 0, d->text->length());
    pos = d->text->utf8_align(pos);
    int start = d->text->line_start(pos);
    int line = d->text->count_lines(0, start) + 1, col = 1;
    for (int p = start; p < pos; p = d->text->next_char(p)) ++col;
    set(*stPos, message("Ln {0}, Col {1}", {std::to_string(line), std::to_string(col)}));
    std::string enc = d->bom ? "UTF-8 BOM" : "UTF-8";
    enc += d->mixed ? tr(" | Mixed EOL") : d->crlf ? " | CRLF" : " | LF";
    set(*stEnc, enc);
    auto modified = std::string(d->modified ? tr("Modified") : tr("Unmodified"));
    if (const auto git = gitStatus.files.find(d->path); git != gitStatus.files.end()) {
      auto code = git->second;
      code.erase(std::remove(code.begin(), code.end(), ' '), code.end());
      modified = code + " · " + modified;
    }
    set(*stMod, modified);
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
    set(*stCheck, escLabel(check));
  }
}

void App::updateLabels() {
  std::map<std::string, int> count;
  for (auto &d : docs) ++count[d->name()];
  for (auto &d : docs) {
    std::string label = d->name();
    if (count[label] > 1 && !d->path.empty())
      label += " (" + u8(d->path.parent_path().filename()) + ")";
    d->page->image(icon(fileIcon(d->path, d->language())));
    static_cast<DocumentTabs *>(body->tabs)->modified(d->page, d->modified);
    d->page->copy_label(escLabel(label).c_str());
    d->page->copy_tooltip(d->path.empty() ? d->untitled.c_str() : u8(d->path).c_str());
  }
  body->tabs->redraw();
  Doc *c = current();
  static_cast<Breadcrumb *>(body->breadcrumb)->path(workspace, c ? c->path : fs::path{},
                                                   c ? c->name() : std::string{});
  std::string title = c ? message("{0} - cedit", {c->name() + (c->modified ? " *" : "")}) : tr("cedit");
  win->copy_label(title.c_str());
}

void App::refreshAll() {
  body->layout();
  updateLabels();
  refreshProblems();
  updateToolbar();
  win->redraw();
}

void App::error(const char *title, const std::string &msg) {
  fl_message_title(title);
  fl_alert("%s", escLabel(msg).c_str());
}

