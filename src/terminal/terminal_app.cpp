#include "app.hpp"

#include "picker.hpp"
#include "terminal_panel.hpp"

namespace {

bool visible(const App &app) {
  return app.body->bottom == BottomPane::Terminal && !app.body->terminalCollapsed;
}

void selectTerminal(App &app) {
  app.body->bottom = BottomPane::Terminal;
  app.body->terminalCollapsed = false;
  app.setToggle(CMD_PANEL, false);
  app.setToggle(CMD_TERMINAL, true);
  app.body->layout();
}

void hideTerminal(App &app) {
  if (app.body->bottom != BottomPane::Terminal) return;
  app.body->bottom = BottomPane::None;
  app.body->terminalMaximized = false;
  app.setToggle(CMD_TERMINAL, false);
  app.body->layout();
  app.focusEditorOrTree();
}

} // namespace

void App::focusEditorOrTree() {
  if (auto *doc = current(); doc && doc->editor->visible_r()) doc->editor->take_focus();
  else body->tree->take_focus();
}

void App::openTerminal(const fs::path &directory, std::string shell) {
  if (!terminalPanel) {
    auto *previous = Fl_Group::current();
    body->begin();
    terminalPanel = new terminal::TerminalPanel([this](terminal::PanelAction action) {
      constexpr Cmd commands[]{CMD_TERMINAL_NEW, CMD_TERMINAL_SHELL, CMD_TERMINAL_RENAME,
                               CMD_TERMINAL_RESTART, CMD_TERMINAL_CLEAR, CMD_TERMINAL_COLLAPSE,
                               CMD_TERMINAL_MAXIMIZE, CMD_TERMINAL_HIDE};
      command(commands[static_cast<int>(action)]);
    }, [this] { hideTerminal(*this); }, [this] { return terminalShortcut(); });
    Fl_Group::current(previous);
    body->terminalPane = terminalPanel;
    applyTerminalPreferences();
  }
  selectTerminal(*this);
  const auto issue = terminalPanel->addSession(directory, std::move(shell));
  if (!issue.empty()) error(tr("Cannot start terminal"), issue);
}

bool App::terminalCommandAvailable(Cmd cmd) const {
  if (cmd == CMD_TERMINAL || cmd == CMD_TERMINAL_NEW || cmd == CMD_TERMINAL_SHELL) return true;
  if (!terminalPanel || terminalPanel->empty()) return false;
  if (cmd == CMD_TERMINAL_COLLAPSE || cmd == CMD_TERMINAL_HIDE) return body->bottom == BottomPane::Terminal;
  return true;
}

void App::terminalCommand(Cmd cmd) {
  if (cmd == CMD_TERMINAL && visible(*this)) {
    hideTerminal(*this);
    return;
  }
  if (cmd == CMD_TERMINAL_HIDE) {
    hideTerminal(*this);
    return;
  }
  if (cmd == CMD_TERMINAL_COLLAPSE) {
    body->terminalCollapsed = !body->terminalCollapsed;
    if (body->terminalCollapsed) body->terminalMaximized = false;
    setToggle(CMD_TERMINAL, !body->terminalCollapsed);
    body->layout();
    if (body->terminalCollapsed) focusEditorOrTree();
    else terminalPanel->focusTerminal();
    return;
  }
  if (cmd == CMD_TERMINAL_CLOSE) {
    terminalPanel->closeActive();
    return;
  }
  if (cmd == CMD_TERMINAL_NEW || cmd == CMD_TERMINAL_SHELL ||
      (cmd == CMD_TERMINAL && (!terminalPanel || terminalPanel->empty()))) {
    std::string shell;
    if (cmd == CMD_TERMINAL_SHELL) {
      const auto shells = terminal::availableShells();
      std::vector<PickerRow> rows{{0, tr("Default Shell"), settings.terminal.shell}};
      for (size_t i = 0; i < shells.size(); ++i)
        rows.push_back({static_cast<int>(i + 1), fs::path(shells[i]).filename().string(), shells[i]});
      const auto choice = pick(tr("Choose Shell"), std::move(rows));
      if (!choice) return;
      if (*choice) shell = shells[*choice - 1];
    }
    const auto directory = projectModel && projectModel->system != project::System::Auto ?
                           workspace : terminal::userHome();
    openTerminal(directory, std::move(shell));
    return;
  }
  if (!visible(*this)) selectTerminal(*this);
  if (auto *widget = terminalPanel->activeWidget()) {
    switch (cmd) {
      case CMD_TERMINAL_MAXIMIZE:
        body->terminalMaximized = !body->terminalMaximized;
        body->layout();
        break;
      case CMD_TERMINAL_RENAME: terminalPanel->renameActive(); break;
      case CMD_TERMINAL_RESTART:
        if (const auto issue = terminalPanel->restart(); !issue.empty())
          error(tr("Cannot start terminal"), issue);
        break;
      case CMD_TERMINAL_CLEAR: terminalPanel->clearActive(); break;
      case CMD_TERMINAL_COPY: widget->copy(); break;
      case CMD_TERMINAL_PASTE: widget->paste(); break;
      case CMD_TERMINAL_FIND: widget->search(); break;
      case CMD_TERMINAL_NEXT: terminalPanel->cycle(1); break;
      case CMD_TERMINAL_PREVIOUS: terminalPanel->cycle(-1); break;
      case CMD_TERMINAL_ZOOM_IN: widget->zoom(1); break;
      case CMD_TERMINAL_ZOOM_OUT: widget->zoom(-1); break;
      case CMD_TERMINAL_ZOOM_RESET: widget->resetZoom(); break;
      default: break;
    }
  }
  terminalPanel->focusTerminal();
}

bool App::terminalShortcut() {
  if (Fl::modal() && Fl::modal() != win) return false;
  const auto toggle = bindings.shortcut(CMD_TERMINAL);
  if (toggle && Fl::test_shortcut(toggle)) {
    command(CMD_TERMINAL);
    return true;
  }
  for (const auto &spec : commandSpecs()) {
    if (!::terminalCommand(spec.command) || spec.command == CMD_TERMINAL) continue;
    const auto key = bindings.shortcut(spec.command);
    if (!key || !Fl::test_shortcut(key)) continue;
    command(spec.command);
    return true;
  }
  if (bindings.shortcut(CMD_TERMINAL_ZOOM_IN) == (FL_CTRL | '+') &&
      (Fl::test_shortcut(FL_CTRL | '=') || Fl::test_shortcut(FL_CTRL | (FL_KP + '+')))) {
    command(CMD_TERMINAL_ZOOM_IN);
    return true;
  }
  return false;
}

void App::applyTerminalPreferences() {
  if (!terminalPanel) return;
  const auto background = uiColor(EditorBg);
  terminalPanel->color(uiColor(WindowBg));
  terminalPanel->configure(settings.terminal, activeLocale, fl_contrast(FL_FOREGROUND_COLOR, background),
                           background, uiColor(TabsBg), uiColor(ActiveTabBg));
}

void App::shutdownTerminal() {
  if (!terminalPanel) return;
  body->remove(terminalPanel);
  delete terminalPanel;
  terminalPanel = nullptr;
  body->terminalPane = nullptr;
}
