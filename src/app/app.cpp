#include "app.hpp"
#include "document_tabs.hpp"
#include "icons.hpp"
#include "breadcrumb.hpp"

void App::build() {
  activeLocale = setUiLocale(settings.locale);
  settings.locale = activeLocale;
  fl_ok = tr("OK");
  fl_cancel = tr("Cancel");
  fl_close = tr("Close");
  fl_yes = tr("Yes");
  fl_no = tr("No");
  wrap = settings.wrap;
  applyFontPreferences();
  bindings.load(settings.shortcuts);
  win = new MainWindow(1200, 800, tr("cedit"));
  menu = new MainMenu(0, 0, 1200, MENU_H);
  buildMenu();
  buildToolbar();

  constexpr int bodyY = MENU_H + TOOLBAR_H + PAD;
  body = new Body(0, bodyY, 1200, 800 - bodyY - STATUS_H);
  body->treeTitle = new Fl_Box(FL_THIN_UP_BOX, 0, 0, 10, 10, tr("File Tree"));
  body->treeTitle->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  body->treeNew = new Fl_Button(0, 0, 10, 10);
  body->treeNew->image(icon(Icon::New));
  body->treeNew->box(FL_THIN_UP_BOX);
  body->treeNew->tooltip(tr("New workspace file or directory"));
  body->treeNew->callback([](Fl_Widget *, void *p) {
    if (Fl::event() != FL_RELEASE || Fl::event_button() == FL_LEFT_MOUSE)
      static_cast<App *>(p)->command(CMD_TREE_NEW_MENU);
  }, this);
  body->tree = new Tree(0, 0, 10, 10);
  body->vsplit = new Splitter(true);
  body->tabs = new DocumentTabs(0, 0, 100, 100, TAB_H);
  auto *tabs = static_cast<DocumentTabs *>(body->tabs);
  tabs->tab_align(FL_ALIGN_CENTER | FL_ALIGN_CLIP | FL_ALIGN_IMAGE_NEXT_TO_TEXT);
  tabs->onContext = [this](Fl_Widget *page) { tabContext(page); };
  tabs->onReorder = [this](int from, int to) { reorderTabs(from, to); };
  body->tabs->end();
  auto *breadcrumb = new Breadcrumb(0, 0, 100, 24);
  breadcrumb->box(FL_FLAT_BOX);
  breadcrumb->activateSegment = [this](const fs::path &path, bool file) {
    if (file) command(CMD_FILE_SYMBOLS);
    else {
      treeReveal = path;
      advanceTreeReveal();
      body->tree->take_focus();
    }
  };
  breadcrumb->end();
  body->breadcrumb = breadcrumb;
  body->welcome = new Fl_Box(FL_DOWN_BOX, 0, 0, 10, 10,
                             tr("Open a file from the workspace tree or the File menu."));
  body->hsplit = new Splitter(false);
  body->header = new Fl_Button(0, 0, 10, 10);
  auto *problems = new DiagnosticBrowser(0, 0, 10, 10);
  body->problems = problems;
  body->treeW = settings.treeWidth;
  body->panelH = settings.panelHeight;
  body->collapsed = settings.panelCollapsed;
  body->bottom = settings.panelCollapsed ? BottomPane::None : BottomPane::Problems;
  body->end();

  status = new Fl_Group(0, 800 - STATUS_H, 1200, STATUS_H);
  status->box(FL_FLAT_BOX);
  body->problemsButton = new Fl_Button(PAD, 800 - STATUS_H, 96, STATUS_H - 2, tr("Problems"));
  body->buildButton = new Fl_Button(PAD + 98, 800 - STATUS_H, 78, STATUS_H - 2, tr("Build"));
  body->terminalButton = new Fl_Button(PAD + 178, 800 - STATUS_H, 96, STATUS_H - 2, tr("Terminal"));
  for (const auto &[button, id] : {std::pair{body->problemsButton, Icon::Problems},
                                  {body->buildButton, Icon::Build}, {body->terminalButton, Icon::Terminal}}) {
    button->image(icon(id, 14));
    button->align(FL_ALIGN_INSIDE | FL_ALIGN_CENTER | FL_ALIGN_IMAGE_NEXT_TO_TEXT);
  }
  body->problemsButton->callback(menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(CMD_PANEL)));
  body->buildButton->callback(menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(CMD_BUILD_LOG)));
  body->terminalButton->callback(menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(CMD_TERMINAL)));
  constexpr int toolsWidth = 278;
  stCheck = statusBox(PAD + toolsWidth, 1200 - 2 * PAD - 390 - toolsWidth);
  stPos = statusBox(1200 - PAD - 390, 150);
  stEnc = statusBox(1200 - PAD - 240, 150);
  stMod = statusBox(1200 - PAD - 90, 90);
  status->resizable(stCheck);
  status->end();
  win->end();
  win->resizable(body);
  win->size_range(720, 460);
  win->size(std::min(settings.width, std::max(720, Fl::w())),
            std::min(settings.height, std::max(460, Fl::h())));
  win->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->quit(); }, this);

  Tree *tree = static_cast<Tree *>(body->tree);
  tree->selectmode(FL_TREE_SELECT_SINGLE);
  tree->item_reselect_mode(FL_TREE_SELECTABLE_ALWAYS);
  tree->sortorder(FL_TREE_SORT_NONE);
  tree->connectorstyle(FL_TREE_CONNECTOR_NONE);
  tree->marginleft(8);
  tree->linespacing(3);
  tree->usericonmarginleft(4);
  tree->labelmarginleft(5);
  tree->box(FL_DOWN_BOX);
  tree->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->treeEvent(); }, this);
  tree->onEnter = [this](Fl_Tree_Item *it) { activate(it, true); };
  tree->onContext = [this](Fl_Tree_Item *it, bool pointer) { treeMenu(it, pointer); };

  body->tabs->handle_overflow(Fl_Tabs::OVERFLOW_PULLDOWN);
  body->tabs->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->tabChanged(); }, this);

  body->vsplit->onDrag = [this](int ex) {
    body->treeW = std::max(120, std::min(ex - body->x() - PAD, body->w() - 320 - 2 * PAD));
    body->layout();
  };
  body->hsplit->onDrag = [this](int ey) {
    const auto height = body->y() + body->h() - PAD - ey;
    if (body->bottom == BottomPane::Terminal) body->terminalH = std::max(120, height);
    else if (body->bottom == BottomPane::Build) body->buildH = std::max(110, height);
    else body->panelH = std::max(90, height);
    body->layout();
  };
  body->header->box(FL_THIN_UP_BOX);
  body->header->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  body->header->clear_visible_focus();
  body->header->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->togglePanel(); }, this);

  static int columns[] = {76, 60, 50, 0};
  problems->column_widths(columns);
  problems->column_char('\t');
  problems->when(FL_WHEN_NEVER);
  problems->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->problemClicked(); }, this);
  problems->onContext = [this](int row, bool pointer) { problemMenu(row, pointer); };

  buildFindDialog();
  Fl::add_timeout(0.06, projectTimer, this);
  Fl::add_timeout(0.06, treeTimer, this);
  applyAppearance();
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
  menu->clearIcons();
  menu->clear();
  for (const auto &spec : commandSpecs()) {
    if (!spec.showInMenu) continue;
    int flags = spec.flags;
    if (spec.command == CMD_PANEL && (body ? body->bottom == BottomPane::Problems : !settings.panelCollapsed))
      flags |= FL_MENU_VALUE;
    if (spec.command == CMD_TERMINAL && body && body->bottom == BottomPane::Terminal &&
        !body->terminalCollapsed) flags |= FL_MENU_VALUE;
    menu->add(tr(spec.menuPath), bindings.shortcut(spec.command), menuCb,
              reinterpret_cast<void *>(static_cast<intptr_t>(spec.command)), flags);
  }
  menu->addIcons();
  menu->redraw();
  if (body) updateToolbar();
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

void App::command(Cmd c, std::string problemText) {
  if (c == CMD_COPY_PROBLEM || c == CMD_PROBLEM_DETAILS) {
    if (problemText.empty()) problemText = selectedProblemText();
    if (!problemText.empty()) problemAction(c, problemText);
    return;
  }
  if (!commandAvailable(c)) return;
  if (treeCommand(c)) {
    fileTreeCommand(c);
    updateToolbar();
    return;
  }
  if (::terminalCommand(c)) {
    terminalCommand(c);
    return;
  }
  Doc *d = current();
  switch (c) {
    case CMD_WORKSPACE: chooseWorkspace(); break;
    case CMD_REFRESH: refreshTree(); refreshGit(); if (!projectBusy) inspectProject(); break;
    case CMD_NEW: newDoc(); break;
    case CMD_NEW_CPP: newDoc(SourceLanguage::Cpp); break;
    case CMD_OPEN: chooseOpen(); break;
    case CMD_SAVE: if (d) save(*d); break;
    case CMD_SAVE_AS: if (d) saveAs(*d); break;
    case CMD_SAVE_ALL: saveAll(); break;
    case CMD_CLOSE: if (d) closeDoc(d->id); break;
    case CMD_QUIT: quit(); break;
    case CMD_UNDO: case CMD_REDO:
      if (d) {
        d->editor->unfoldForEdit();
        if (c == CMD_UNDO) Fl_Text_Editor::kf_undo(0, d->editor);
        else Fl_Text_Editor::kf_redo(0, d->editor);
      }
      break;
    case CMD_CUT: case CMD_COPY: case CMD_PASTE:
      if (Fl::focus() == body->tree) {
        const auto action = c == CMD_CUT ? CMD_TREE_CUT : c == CMD_COPY ? CMD_TREE_COPY : CMD_TREE_PASTE;
        if (fileTreeCommandAvailable(action)) fileTreeCommand(action);
      } else if (d) {
        if (c == CMD_COPY) {
          int first, last;
          if (d->editor->sourceSelection(first, last)) {
            std::unique_ptr<char, decltype(&std::free)> text(d->text->text_range(first, last), std::free);
            Fl::copy(text.get(), last - first, 1);
          }
        } else {
          d->editor->unfoldForEdit();
          if (c == CMD_CUT) Fl_Text_Editor::kf_cut(0, d->editor);
          else Fl_Text_Editor::kf_paste(0, d->editor);
        }
      }
      break;
    case CMD_SELECT_ALL: if (d) { d->editor->unfoldForEdit(); Fl_Text_Editor::kf_select_all(0, d->editor); } break;
    case CMD_FIND: showFind(false); break;
    case CMD_FIND_IN_FILES: findInFiles(); break;
    case CMD_REPLACE: showFind(true); break;
    case CMD_GOTO: gotoLine(); break;
    case CMD_DEFINITION: goToDefinition(); break;
    case CMD_NAVIGATE_BACK: navigateBack(); break;
    case CMD_WRAP:
      wrap = !wrap;
      settings.wrap = wrap;
      for (auto &doc : docs) applyView(*doc);
      savePreferences();
      break;
    case CMD_PANEL: togglePanel(); break;
    case CMD_NEXT_TAB: cycleTab(1); break;
    case CMD_PREV_TAB: cycleTab(-1); break;
    case CMD_ZOOM_IN: setFontSize(fontSize + 1); break;
    case CMD_ZOOM_OUT: setFontSize(fontSize - 1); break;
    case CMD_ZOOM_RESET: setFontSize(DEFAULT_FONT_SIZE); break;
    case CMD_CHECK:
      if (body->bottom != BottomPane::Problems) togglePanel();
      runCheck();
      break;
    case CMD_FONT: showPreferences(PreferencesPage::EditorFont); break;
    case CMD_KEYS: commandPalette(CommandList::Shortcuts); break;
    case CMD_ABOUT:
      fl_message_title(tr("About"));
      fl_message("%s\n\n%s\n%s",
                 tr("cedit: a lightweight C/C++ IDE\nFLTK, libclang and clangd"),
                 "FamFamFam Silk 1.3 — Mark James (CC BY 2.5)",
                 "http://www.famfamfam.com/lab/icons/silk/");
      break;
    case CMD_PALETTE: commandPalette(); break;
    case CMD_QUICK_OPEN: quickOpen(); break;
    case CMD_FILE_SYMBOLS: fileSymbols(); break;
    case CMD_TOGGLE_FOLD:
      if (d) d->editor->toggleFold(d->editor->sourceCursor());
      break;
    case CMD_NEXT_PROBLEM: cycleProblem(1); break;
    case CMD_PREV_PROBLEM: cycleProblem(-1); break;
    case CMD_FOCUS: focusPane(1); break;
    case CMD_FOCUS_BACK: focusPane(-1); break;
    case CMD_SMALLER_TREE: case CMD_LARGER_TREE:
      body->treeW = std::clamp(body->tree->w() + (c == CMD_LARGER_TREE ? 24 : -24),
                               120, body->w() - 320 - 2 * PAD);
      body->layout();
      break;
    case CMD_SMALLER_PANEL: case CMD_LARGER_PANEL:
      if (body->bottom != BottomPane::Problems) togglePanel();
      body->panelH = std::clamp(body->problems->h() + HEADER_H +
                               (c == CMD_LARGER_PANEL ? 20 : -20), 90, body->h() - 180);
      body->layout();
      break;
    case CMD_DATABASE: chooseDatabase(); break;
    case CMD_LANGUAGE: showPreferences(PreferencesPage::Language); break;
    case CMD_REBIND: commandPalette(CommandList::Rebind); break;
    case CMD_PREFERENCES: showPreferences(); break;
    case CMD_BUILD_PROFILE: case CMD_SELECT_BUILD_CONFIGURATION: case CMD_BUILD_TARGET: case CMD_PROJECT_INFO:
    case CMD_CONFIGURE_PROJECT: case CMD_BUILD: case CMD_CAPTURE_DATABASE:
    case CMD_BUILD_LOG: case CMD_CANCEL_BUILD: case CMD_RUN_PROFILE:
    case CMD_RUN: case CMD_BUILD_RUN: case CMD_DEBUG_START:
      projectCommand(c);
      break;
    case CMD_DEBUG_CONTINUE: case CMD_DEBUG_PAUSE: case CMD_DEBUG_NEXT: case CMD_DEBUG_STEP:
    case CMD_DEBUG_FINISH: case CMD_DEBUG_STOP: case CMD_DEBUG_BREAKPOINT: case CMD_DEBUG_INSPECT:
    case CMD_DEBUG_BREAKPOINTS:
      debugCommand(c);
      break;
    default: break; // file tree commands are dispatched above
  }
  updateStatus();
  updateToolbar();
}

App *App::instance = nullptr;

void App::menuCb(Fl_Widget *, void *data) {
  instance->command(static_cast<Cmd>(reinterpret_cast<intptr_t>(data)));
}

void statusChanged() {
  if (App::instance) App::instance->updateStatus();
}

bool appKey() {
  App *app = App::instance;
  if (!app || (Fl::modal() && Fl::modal() != app->win)) return false;
  if (Fl::event_key() == FL_Escape && Fl::focus() == app->body->problems) {
    app->togglePanel();
    return true;
  }
  for (const auto &spec : commandSpecs()) {
    if (spec.terminalOnly) continue;
    if (treeCommand(spec.command) && Fl::focus() != app->body->tree) continue;
    const auto key = app->bindings.shortcut(spec.command);
    if (!key || !Fl::test_shortcut(key)) continue;
    if (app->commandAvailable(spec.command)) app->command(spec.command);
    return true;
  }
  if (app->bindings.shortcut(CMD_ZOOM_IN) == (FL_CTRL | '+') && Fl::test_shortcut(FL_CTRL | '=')) {
    app->command(CMD_ZOOM_IN);
    return true;
  }
  return false;
}

