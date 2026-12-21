#include "app.hpp"

void App::buildFindDialog() {
  Fl_Group::current(nullptr);
  findWin = new Fl_Double_Window(460, 156, tr("Find"));
  findIn = new Fl_Input(110, 10, 340, 28, tr("Find:"));
  replIn = new Fl_Input(110, 44, 340, 28, tr("Replace with:"));
  findCase = new Fl_Check_Button(110, 78, 110, 24, tr("Match case"));
  findMsg = new Fl_Box(200, 78, 250, 24);
  findMsg->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  auto *next = new Fl_Return_Button(10, 114, 100, 30, tr("Next"));
  auto *prev = new Fl_Button(120, 114, 100, 30, tr("Previous"));
  replOne = new Fl_Button(230, 114, 100, 30, tr("Replace"));
  replAll = new Fl_Button(340, 114, 110, 30, tr("Replace All"));
  findWin->end();
  findWin->set_non_modal();
  findWin->callback([](Fl_Widget *window, void *data) {
    window->hide();
    if (Doc *doc = static_cast<App *>(data)->current()) doc->editor->take_focus();
  }, this);
  next->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(true); }, this);
  prev->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(false); }, this);
  replOne->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceOne(); }, this);
  replAll->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceAll(); }, this);
}

void App::showFind(bool replace) {
  Doc *d = current();
  int first = 0, last = 0;
  if (d && d->editor->sourceSelection(first, last)) {
    char *s = d->text->text_range(first, last);
    if (!std::strchr(s, '\n')) findIn->value(s);
    free(s);
  }
  for (Fl_Widget *w : {static_cast<Fl_Widget *>(replIn), static_cast<Fl_Widget *>(replOne),
                       static_cast<Fl_Widget *>(replAll)}) {
    if (replace) w->show();
    else w->hide();
  }
  findWin->label(replace ? tr("Replace") : tr("Find"));
  findMsg->label("");
  if (!findWin->shown()) findWin->position(win->x() + win->w() - 490, win->y() + 70);
  findWin->show();
  findIn->take_focus();
  findIn->insert_position(findIn->size(), 0);
  findWin->redraw();
}

std::string App::searchable(const char *s) {
  return findCase->value() ? std::string(s) : lowerAscii(s);
}

bool App::find(bool forward) {
  Doc *d = current();
  std::string needle = searchable(findIn->value());
  if (!d || needle.empty()) return false;
  std::string hay = searchable(d->content().c_str());
  int a = 0, b = 0;
  bool sel = d->editor->sourceSelection(a, b);
  size_t cur = static_cast<size_t>(d->editor->sourceCursor());
  size_t at;
  bool wrapped = false;
  if (forward) {
    at = hay.find(needle, sel ? static_cast<size_t>(b) : cur);
    if (at == std::string::npos) { at = hay.find(needle); wrapped = true; }
  } else {
    size_t from = sel ? static_cast<size_t>(a) : cur;
    at = from == 0 ? std::string::npos : hay.rfind(needle, from - 1);
    if (at == std::string::npos) { at = hay.rfind(needle); wrapped = true; }
  }
  if (at == std::string::npos) {
    findMsg->label(tr("Not found"));
    findWin->redraw();
    return false;
  }
  int s = static_cast<int>(at), e = static_cast<int>(at + needle.size());
  d->editor->selectSource(s, e);
  findMsg->label(wrapped ? tr("Search wrapped around") : "");
  findWin->redraw();
  updateStatus();
  return true;
}

void App::replaceOne() {
  Doc *d = current();
  if (!d) return;
  d->editor->unfoldForEdit();
  std::string needle = searchable(findIn->value());
  int a = 0, b = 0;
  if (d->text->selection_position(&a, &b)) {
    char *s = d->text->selection_text();
    bool match = searchable(s) == needle;
    free(s);
    if (match) {
      std::string r = replIn->value();
      d->text->replace(a, b, r.c_str());
      d->text->unselect();
      d->editor->insert_position(a + static_cast<int>(r.size()));
    }
  }
  find(true);
  updateStatus();
}

void App::replaceAll() {
  Doc *d = current();
  std::string needle = searchable(findIn->value());
  if (!d || needle.empty()) return;
  std::string text = d->content(), hay = searchable(text.c_str()), repl = replIn->value();
  size_t first = hay.find(needle);
  int count = 0;
  if (first != std::string::npos) {
    d->editor->unfoldForEdit();
    std::string out;
    size_t pos = first, last = first, at;
    while ((at = hay.find(needle, pos)) != std::string::npos) {
      out.append(text, pos, at - pos);
      out += repl;
      pos = last = at + needle.size();
      ++count;
    }
    // replace the whole span at once so one undo restores it
    d->text->unselect();
    d->text->replace(static_cast<int>(first), static_cast<int>(last), out.c_str());
    d->editor->insert_position(static_cast<int>(first + out.size()));
    d->editor->show_insert_position();
  }
  findMsg->copy_label(message("Replaced: {0}", {std::to_string(count)}).c_str());
  findWin->redraw();
  updateStatus();
}

void App::gotoLine() {
  Doc *d = current();
  if (!d) return;
  int max = d->lineCount;
  fl_message_title(tr("Go to Line"));
  const char *s = fl_input("%s", "", message("Line number (1 - {0}):", {std::to_string(max)}).c_str());
  if (!s) return;
  char *end = nullptr;
  long n = std::strtol(s, &end, 10);
  if (end == s || *end || n < 1) {
    error(tr("Go to Line"), tr("Please enter a valid line number."));
    return;
  }
  jumpTo(*d, static_cast<int>(std::min<long>(n, max)), 1);
}

