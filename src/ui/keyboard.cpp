#include "app.hpp"

#include "picker.hpp"
#include "terminal_panel.hpp"

#include <atomic>
#include <future>

bool App::commandAvailable(Cmd command) {
  if (treeCommand(command)) return fileTreeCommandAvailable(command);
  if (::terminalCommand(command)) return terminalCommandAvailable(command);
  if (command == CMD_TOGGLE_FOLD) {
    auto *doc = current();
    return doc && doc->editor->canFold(doc->editor->sourceCursor());
  }
  if (command == CMD_FILE_SYMBOLS) {
    auto *doc = current();
    return doc && doc->language() != SourceLanguage::None;
  }
  switch (command) {
    case CMD_CANCEL_BUILD: return projectBusy || (debugActive() && debugStatus != debug::Status::Stopping);
    case CMD_BUILD_PROFILE: case CMD_SELECT_BUILD_CONFIGURATION: case CMD_BUILD_TARGET:
    case CMD_CONFIGURE_PROJECT: case CMD_BUILD: case CMD_RUN: case CMD_BUILD_RUN:
    case CMD_CAPTURE_DATABASE: case CMD_DEBUG_START:
      return !workspace.empty() && !treeOperation && !projectBusy && !debugActive();
    default: break;
  }
  if (treeOperation && (command == CMD_SAVE || command == CMD_SAVE_AS || command == CMD_SAVE_ALL ||
                        command == CMD_WORKSPACE || command == CMD_QUIT)) return false;
  if (Fl::focus() == body->tree && (command == CMD_CUT || command == CMD_COPY || command == CMD_PASTE))
    return fileTreeCommandAvailable(command == CMD_CUT ? CMD_TREE_CUT :
                                    command == CMD_COPY ? CMD_TREE_COPY : CMD_TREE_PASTE);
  if (command == CMD_NEXT_PROBLEM || command == CMD_PREV_PROBLEM) return !shown.empty();
  if (command == CMD_COPY_PROBLEM || command == CMD_PROBLEM_DETAILS)
    return body->problems->visible_r() && current() && problemAt(body->problems->value());
  for (const auto &spec : commandSpecs())
    if (spec.command == command) return !spec.needsDocument || current();
  return false;
}

void App::fileSymbols() {
  auto *doc = current();
  if (!doc) return;
  const auto id = doc->id;
  const auto revision = doc->rev;
  const auto rowsFor = [](const std::vector<Symbol> &symbols) {
    std::vector<PickerRow> rows;
    for (size_t i = 0; i < symbols.size(); ++i)
      rows.push_back({static_cast<int>(i), symbols[i].name,
                      message("Line {0}", {std::to_string(symbols[i].line)})});
    return rows;
  };
  const auto loader = [this, id, revision, &rowsFor]() -> std::optional<std::vector<PickerRow>> {
    auto *live = byId(id);
    if (!live || live->rev != revision) return std::vector<PickerRow>{};
    if (live->structureRev == revision) return rowsFor(live->structure.symbols);
    if (live->analysisStatus == AnalysisStatus::TooLarge) return std::vector<PickerRow>{};
    return {};
  };
  auto rows = loader();
  if (!rows) runCheck();
  const auto selected = rows ? pick(tr("File Symbols"), std::move(*rows)) : pick(tr("File Symbols"), {}, loader);
  auto *live = byId(id);
  if (!selected || !live || live->rev != revision || live->structureRev != revision ||
      static_cast<size_t>(*selected) >= live->structure.symbols.size()) return;
  const auto &symbol = live->structure.symbols[static_cast<size_t>(*selected)];
  jumpTo(*live, symbol.line, symbol.column);
}

void App::commandPalette(CommandList mode) {
  const bool rebind = mode == CommandList::Rebind;
  const bool viewOnly = mode == CommandList::ViewShortcuts;
  const bool shortcutsOnly = mode == CommandList::Shortcuts || viewOnly;
  std::vector<PickerRow> rows;
  for (const auto &spec : commandSpecs()) {
    if ((!rebind && spec.command == CMD_PALETTE) ||
        (shortcutsOnly && (!bindings.shortcut(spec.command) || spec.command == CMD_KEYS))) continue;
    const bool enabled = viewOnly || rebind || commandAvailable(spec.command);
    auto key = bindings.shortcut(spec.command);
    std::string detail = key ? fl_shortcut_label(key) : "";
    if (!enabled) detail += detail.empty() ? tr("Unavailable") : message(" · {0}", {tr("Unavailable")});
    rows.push_back({spec.command, commandLabel(spec), std::move(detail), enabled});
  }
  const auto picked = pick(rebind ? tr("Change Shortcut") :
                           shortcutsOnly ? tr("Keyboard Shortcuts") : tr("Command Palette"), std::move(rows));
  if (!picked || viewOnly) return;
  const auto selected = static_cast<Cmd>(*picked);
  if (!rebind) {
    command(selected);
    return;
  }
  for (const auto &spec : commandSpecs()) {
    if (spec.command != selected) continue;
    const auto saved = settings.shortcuts.find(spec.id);
    fl_message_title(tr("Change Shortcut"));
    const char *entry = fl_input(tr("Shortcut for %s (e.g. Ctrl+K or F9).\nEmpty restores the default; None removes it."),
                                saved == settings.shortcuts.end() ? "" : saved->second.c_str(),
                                commandLabel(spec).c_str());
    if (!entry) return;
    std::string value(entry), issue;
    if (!bindings.rebind(selected, value, issue)) {
      error(tr("Invalid Shortcut"), issue);
      return;
    }
    if (value.empty()) settings.shortcuts.erase(spec.id);
    else settings.shortcuts[spec.id] = value;
    buildMenu();
    savePreferences();
    return;
  }
}

void App::focusPane(int direction) {
  std::vector<Fl_Widget *> panes{body->tree};
  if (Doc *d = current(); d && d->editor->visible_r()) panes.push_back(d->editor);
  if (body->bottom == BottomPane::Problems) panes.push_back(body->problems);
  if (body->bottom == BottomPane::Build && taskLog) panes.push_back(taskLog);
  if (terminalPanel && terminalPanel->visible_r()) panes.push_back(terminalPanel);
  panes.erase(std::remove_if(panes.begin(), panes.end(), [](auto *pane) { return !pane->visible_r(); }), panes.end());
  if (panes.empty()) return;
  auto *focused = terminalPanel && terminalPanel->hasFocus() ? static_cast<Fl_Widget *>(terminalPanel) : Fl::focus();
  const auto it = std::find(panes.begin(), panes.end(), focused);
  const auto focus = [this](Fl_Widget *widget) {
    if (widget == terminalPanel) terminalPanel->focusTerminal();
    else widget->take_focus();
  };
  if (it == panes.end()) {
    focus(direction > 0 ? panes.front() : panes.back());
  } else {
    const auto size = static_cast<int>(panes.size());
    const auto index = static_cast<int>(it - panes.begin());
    focus(panes[(index + direction + size) % size]);
  }
}

void App::cycleProblem(int direction) {
  if (shown.empty()) return;
  if (body->bottom != BottomPane::Problems) togglePanel();
  const int count = static_cast<int>(shown.size());
  const int before = body->problems->value() - 2;
  const int index = before < 0 ? (direction > 0 ? 0 : count - 1) : (before + direction + count) % count;
  body->problems->value(index + 2);
  body->problems->display(index + 2);
  problemClicked();
}

void App::rememberFile(const fs::path &path) {
  if (path.empty()) return;
  auto &recent = settings.recentFiles;
  recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
  recent.insert(recent.begin(), path);
  if (recent.size() > 32) recent.resize(32);
}

void App::quickOpen() {
  auto rowsFor = [root = workspace](const std::vector<fs::path> &files) {
    std::vector<PickerRow> rows;
    for (size_t i = 0; i < files.size(); ++i)
      rows.push_back({static_cast<int>(i), u8(files[i].filename()), u8(files[i].lexically_relative(root))});
    return rows;
  };
  std::vector<fs::path> files;
  for (const auto &recent : settings.recentFiles) {
    const auto relative = recent.lexically_relative(workspace);
    if (!relative.empty() && *relative.begin() != "..")
      files.push_back(recent);
  }
  const auto startScan = [this] {
    quickIndexRoot = workspace;
    cancelQuickIndex = std::make_shared<std::atomic<bool>>(false);
    quickIndex = std::async(std::launch::async, [root = workspace, cancel = cancelQuickIndex] {
      std::vector<fs::path> all;
      std::error_code ec;
      fs::recursive_directory_iterator item(root, fs::directory_options::skip_permission_denied, ec), end;
      for (size_t visited = 0; !*cancel && !ec && item != end && visited < 50000;
           item.increment(ec), ++visited) {
        std::error_code status;
        const auto &path = item->path();
        if (item->is_directory(status)) {
          const auto name = u8(path.filename());
          if (name == ".git" || name == ".cache" || name == ".cedit" || name == "build" ||
              name.starts_with("build-") || name.starts_with("cmake-build-") ||
              fs::exists(path / "CMakeCache.txt", status))
            item.disable_recursion_pending();
        } else if (item->is_regular_file(status)) {
          all.push_back(path);
        }
      }
      if (!*cancel) std::sort(all.begin(), all.end());
      return all;
    });
  };
  if (!quickIndex.valid()) startScan();
  const auto selected = pick(tr("Quick Open"), rowsFor(files), [&]() -> std::optional<std::vector<PickerRow>> {
    if (quickIndex.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
    auto all = quickIndex.get();
    if (*cancelQuickIndex || quickIndexRoot != workspace) {
      startScan();
      return {};
    }
    const std::set<fs::path> recent(files.begin(), files.end());
    for (auto &file : all)
      if (!recent.contains(file)) files.push_back(std::move(file));
    return rowsFor(files);
  }, true);
  if (quickIndex.valid()) *cancelQuickIndex = true;
  if (selected) openFile(files[*selected]);
}
