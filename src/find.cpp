#include "app.hpp"

void App::buildFindDialog() {
  Fl_Group::current(nullptr);
  findWin = new Fl_Double_Window(460, 156, "Find");
  findIn = new Fl_Input(110, 10, 340, 28, "Find:");
  replIn = new Fl_Input(110, 44, 340, 28, "Replace with:");
  findCase = new Fl_Check_Button(110, 78, 110, 24, "Match case");
  findMsg = new Fl_Box(200, 78, 250, 24);
  findMsg->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  auto *next = new Fl_Return_Button(10, 114, 100, 30, "Next");
  auto *prev = new Fl_Button(120, 114, 100, 30, "Previous");
  replOne = new Fl_Button(230, 114, 100, 30, "Replace");
  replAll = new Fl_Button(340, 114, 110, 30, "Replace All");
  findWin->end();
  findWin->set_non_modal();
  next->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(true); }, this);
  prev->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(false); }, this);
  replOne->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceOne(); }, this);
  replAll->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceAll(); }, this);
}

void App::showFind(bool replace) {
  Doc *d = current();
  if (d && d->text->selected()) {
    char *s = d->text->selection_text();
    if (!std::strchr(s, '\n')) findIn->value(s);
    free(s);
  }
  for (Fl_Widget *w : {static_cast<Fl_Widget *>(replIn), static_cast<Fl_Widget *>(replOne),
                       static_cast<Fl_Widget *>(replAll)}) {
    if (replace) w->show();
    else w->hide();
  }
  findWin->label(replace ? "Replace" : "Find");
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

std::string App::docText(Doc &d) {
  char *t = d.text->text();
  std::string s = t;
  free(t);
  return s;
}

bool App::find(bool forward) {
  Doc *d = current();
  std::string needle = searchable(findIn->value());
  if (!d || needle.empty()) return false;
  std::string hay = searchable(docText(*d).c_str());
  int a = 0, b = 0;
  bool sel = d->text->selection_position(&a, &b) != 0;
  size_t cur = static_cast<size_t>(d->editor->insert_position());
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
    findMsg->label("Not found");
    findWin->redraw();
    return false;
  }
  int s = static_cast<int>(at), e = static_cast<int>(at + needle.size());
  d->text->select(s, e);
  d->editor->insert_position(e);
  d->editor->show_insert_position();
  findMsg->label(wrapped ? "Search wrapped around" : "");
  findWin->redraw();
  updateStatus();
  return true;
}

void App::replaceOne() {
  Doc *d = current();
  if (!d) return;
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
  std::string text = docText(*d), hay = searchable(text.c_str()), repl = replIn->value();
  size_t first = hay.find(needle);
  int count = 0;
  if (first != std::string::npos) {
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
  static char msg[64];
  std::snprintf(msg, sizeof msg, "Replaced: %d", count);
  findMsg->label(msg);
  findWin->redraw();
  updateStatus();
}

void App::gotoLine() {
  Doc *d = current();
  if (!d) return;
  int max = d->text->count_lines(0, d->text->length()) + 1;
  fl_message_title("Go to Line");
  const char *s = fl_input("Line number (1 - %d):", "", max);
  if (!s) return;
  char *end = nullptr;
  long n = std::strtol(s, &end, 10);
  if (end == s || *end || n < 1) {
    error("Go to Line", "Please enter a valid line number.");
    return;
  }
  jumpTo(*d, static_cast<int>(std::min<long>(n, max)), 1);
}

