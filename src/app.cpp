#include "app.hpp"

void App::build() {
  win = new MainWindow(1200, 800, "C Editor");
  menu = new Fl_Menu_Bar(0, 0, 1200, MENU_H);
  buildMenu();

  body = new Body(0, MENU_H + PAD, 1200, 800 - MENU_H - STATUS_H - PAD);
  body->tree = new Tree(0, 0, 10, 10);
  body->vsplit = new Splitter(true);
  body->tabs = new Fl_Tabs(0, 0, 100, 100);
  body->tabs->end();
  body->welcome = new Fl_Box(FL_DOWN_BOX, 0, 0, 10, 10,
                             "Click a file in the tree to open it,\nor press Ctrl+N (new) / Ctrl+O (open)");
  body->hsplit = new Splitter(false);
  body->header = new Fl_Button(0, 0, 10, 10);
  body->problems = new Fl_Hold_Browser(0, 0, 10, 10);
  body->end();

  status = new Fl_Group(0, 800 - STATUS_H, 1200, STATUS_H);
  stPos = statusBox(PAD, 150);
  stEnc = statusBox(PAD + 150, 150);
  stMod = statusBox(PAD + 300, 90);
  stCheck = statusBox(PAD + 390, 1200 - 2 * PAD - 390);
  status->resizable(stCheck);
  status->end();
  win->end();
  win->resizable(body);
  win->size_range(720, 460);
  win->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->quit(); }, this);

  Tree *tree = static_cast<Tree *>(body->tree);
  tree->selectmode(FL_TREE_SELECT_SINGLE);
  tree->item_reselect_mode(FL_TREE_SELECTABLE_ALWAYS);
  tree->sortorder(FL_TREE_SORT_NONE);
  tree->box(FL_DOWN_BOX);
  tree->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->treeEvent(); }, this);
  tree->onEnter = [this](Fl_Tree_Item *it) { activate(it, true); };

  body->tabs->handle_overflow(Fl_Tabs::OVERFLOW_PULLDOWN);
  body->tabs->selection_color(FL_WHITE);
  body->tabs->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->tabChanged(); }, this);
  body->welcome->labelcolor(fl_rgb_color(70, 70, 70));

  body->vsplit->onDrag = [this](int ex) {
    body->treeW = std::max(120, std::min(ex - body->x() - PAD, body->w() - 320 - 2 * PAD));
    body->layout();
  };
  body->hsplit->onDrag = [this](int ey) {
    body->panelH = std::max(90, std::min(body->y() + body->h() - ey, body->h() - 180));
    body->layout();
  };
  body->header->box(FL_THIN_UP_BOX);
  body->header->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  body->header->clear_visible_focus();
  body->header->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->togglePanel(); }, this);

  static int columns[] = {76, 60, 50, 0};
  body->problems->column_widths(columns);
  body->problems->column_char('\t');
  body->problems->when(FL_WHEN_RELEASE_ALWAYS);
  body->problems->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->problemClicked(); }, this);

  buildStyles();
  buildFindDialog();
  body->layout();
  refreshAll();
}

Fl_Box * App::statusBox(int X, int W) {
  Fl_Box *b = new Fl_Box(FL_THIN_DOWN_BOX, X, 800 - STATUS_H, W, STATUS_H - 2, "");
  b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
  b->labelsize(13);
  return b;
}

void App::buildMenu() {
  auto add = [this](const char *path, int key, Cmd c, int flags = 0) {
    menu->add(path, key, menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(c)), flags);
  };
  add("&File/Open &Workspace...", FL_CTRL + FL_SHIFT + 'o', CMD_WORKSPACE);
  add("&File/&Refresh Tree", FL_F + 5, CMD_REFRESH, FL_MENU_DIVIDER);
  add("&File/&New", FL_CTRL + 'n', CMD_NEW);
  add("&File/&Open...", FL_CTRL + 'o', CMD_OPEN, FL_MENU_DIVIDER);
  add("&File/&Save", FL_CTRL + 's', CMD_SAVE);
  add("&File/Save &As...", FL_CTRL + FL_SHIFT + 's', CMD_SAVE_AS);
  add("&File/Save A&ll", FL_CTRL + FL_ALT + 's', CMD_SAVE_ALL, FL_MENU_DIVIDER);
  add("&File/&Close Tab", FL_CTRL + 'w', CMD_CLOSE);
  add("&File/E&xit", FL_CTRL + 'q', CMD_QUIT);
  add("&Edit/&Undo", FL_CTRL + 'z', CMD_UNDO);
  add("&Edit/&Redo", FL_CTRL + 'y', CMD_REDO, FL_MENU_DIVIDER);
  add("&Edit/Cu&t", FL_CTRL + 'x', CMD_CUT);
  add("&Edit/&Copy", FL_CTRL + 'c', CMD_COPY);
  add("&Edit/&Paste", FL_CTRL + 'v', CMD_PASTE);
  add("&Edit/Select &All", FL_CTRL + 'a', CMD_SELECT_ALL, FL_MENU_DIVIDER);
  add("&Edit/&Find...", FL_CTRL + 'f', CMD_FIND);
  add("&Edit/&Replace...", FL_CTRL + 'h', CMD_REPLACE);
  add("&Edit/&Go to Line...", FL_CTRL + 'g', CMD_GOTO);
  add("&View/&Word Wrap", 0, CMD_WRAP, FL_MENU_TOGGLE | FL_MENU_VALUE);
  add("&View/&Problems Panel", FL_CTRL + 'j', CMD_PANEL, FL_MENU_TOGGLE | FL_MENU_VALUE | FL_MENU_DIVIDER);
  add("&View/&Next Tab", FL_CTRL + FL_Tab, CMD_NEXT_TAB);
  add("&View/Previous Ta&b", FL_CTRL + FL_SHIFT + FL_Tab, CMD_PREV_TAB, FL_MENU_DIVIDER);
  add("&View/Zoom &In", FL_CTRL + '+', CMD_ZOOM_IN);
  add("&View/Zoom &Out", FL_CTRL + '-', CMD_ZOOM_OUT);
  add("&View/Reset &Zoom", FL_CTRL + '0', CMD_ZOOM_RESET);
  add("&Tools/&Check Syntax", FL_F + 7, CMD_CHECK);
  add("&Tools/Select &Font...", FL_CTRL + FL_SHIFT + 'f', CMD_FONT);
  add("&Help/&Keyboard Shortcuts", FL_F + 1, CMD_KEYS);
  add("&Help/&About", 0, CMD_ABOUT);
}

void App::setToggle(Cmd c, bool on) {
  for (int i = 0; i < menu->size(); ++i) {
    Fl_Menu_Item *m = const_cast<Fl_Menu_Item *>(menu->menu() + i);
    if (m->label() && m->callback_ == menuCb &&
        reinterpret_cast<intptr_t>(m->user_data()) == c) {
      if (on) m->set();
      else m->clear();
    }
  }
}

void App::command(Cmd c) {
  Doc *d = current();
  switch (c) {
    case CMD_WORKSPACE: chooseWorkspace(); break;
    case CMD_REFRESH: refreshTree(); break;
    case CMD_NEW: newDoc(); break;
    case CMD_OPEN: chooseOpen(); break;
    case CMD_SAVE: if (d) save(*d); break;
    case CMD_SAVE_AS: if (d) saveAs(*d); break;
    case CMD_SAVE_ALL: saveAll(); break;
    case CMD_CLOSE: if (d) closeDoc(d->id); break;
    case CMD_QUIT: quit(); break;
    case CMD_UNDO: if (d) Fl_Text_Editor::kf_undo(0, d->editor); break;
    case CMD_REDO: if (d) Fl_Text_Editor::kf_redo(0, d->editor); break;
    case CMD_CUT: if (d) Fl_Text_Editor::kf_cut(0, d->editor); break;
    case CMD_COPY: if (d) Fl_Text_Editor::kf_copy(0, d->editor); break;
    case CMD_PASTE: if (d) Fl_Text_Editor::kf_paste(0, d->editor); break;
    case CMD_SELECT_ALL: if (d) Fl_Text_Editor::kf_select_all(0, d->editor); break;
    case CMD_FIND: showFind(false); break;
    case CMD_REPLACE: showFind(true); break;
    case CMD_GOTO: gotoLine(); break;
    case CMD_WRAP:
      wrap = !wrap;
      setToggle(CMD_WRAP, wrap);
      for (auto &doc : docs) applyView(*doc);
      break;
    case CMD_PANEL: togglePanel(); break;
    case CMD_NEXT_TAB: cycleTab(1); break;
    case CMD_PREV_TAB: cycleTab(-1); break;
    case CMD_ZOOM_IN: setFont(font, fontSize + 1); break;
    case CMD_ZOOM_OUT: setFont(font, fontSize - 1); break;
    case CMD_ZOOM_RESET: setFont(font, DEFAULT_FONT_SIZE); break;
    case CMD_CHECK:
      if (body->collapsed) togglePanel();
      runCheck();
      break;
    case CMD_FONT: chooseFont(); break;
    case CMD_KEYS:
      fl_message_title("Keyboard Shortcuts");
      fl_message("%s",
                 "Ctrl+N New    Ctrl+O Open    Ctrl+Shift+O Open workspace\n"
                 "Ctrl+S Save    Ctrl+Shift+S Save as    Ctrl+Alt+S Save all\n"
                 "Ctrl+W Close tab    Ctrl+Tab / Ctrl+Shift+Tab Switch tabs\n"
                 "Ctrl+Z Undo    Ctrl+Y Redo    Ctrl+X/C/V/A Cut/Copy/Paste/All\n"
                 "Ctrl+F Find    Ctrl+H Replace    Ctrl+G Go to line\n"
                 "Ctrl+Plus/Minus/0 Font size    Ctrl+J Problems panel\n"
                 "F5 Refresh tree    F7 Check syntax    Ctrl+Q Exit");
      break;
    case CMD_ABOUT:
      fl_message_title("About");
      fl_message("%s", "cedit: a lightweight C editor\nC++17 + FLTK 1.4\nSettings last only for this session.");
      break;
  }
  updateStatus();
}

App *App::instance = nullptr;

void App::menuCb(Fl_Widget *, void *data) {
  instance->command(static_cast<Cmd>(reinterpret_cast<intptr_t>(data)));
}

void statusChanged() {
  if (App::instance) App::instance->updateStatus();
}

bool currentDocDiags(const Editor *ed, const std::vector<Diag> *&out) {
  if (!App::instance) return false;
  for (auto &d : App::instance->docs)
    if (d->editor == ed) {
      out = &d->diags;
      return true;
    }
  return false;
}

bool appKey() {
  App *app = App::instance;
  if (!app) return false;
  int key = Fl::event_key();
  bool ctrl = Fl::event_ctrl() != 0, alt = Fl::event_alt() != 0, shift = Fl::event_shift() != 0;
  if (ctrl && !alt) {
    if (key == FL_Tab || key == 0xfe20 /* ISO_Left_Tab */) {
      app->command(shift ? CMD_PREV_TAB : CMD_NEXT_TAB);
      return true;
    }
    if (key == '=' || key == '+' || key == FL_KP + '+') { app->command(CMD_ZOOM_IN); return true; }
    if (key == '-' || key == FL_KP + '-') { app->command(CMD_ZOOM_OUT); return true; }
    if (key == '0' || key == FL_KP + '0') { app->command(CMD_ZOOM_RESET); return true; }
  }
  if (ctrl || alt || (key > FL_F && key <= FL_F_Last))
    return app->menu->handle(FL_SHORTCUT) != 0;
  return false;
}

