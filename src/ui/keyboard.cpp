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
  if (command == CMD_FILE_SYMBOLS || command == CMD_DEFINITION) {
    auto *doc = current();
    return doc && doc->language() != SourceLanguage::None &&
           (command != CMD_DEFINITION || doc->text->length() <= 2 * 1024 * 1024);
  }
  switch (command) {
    case CMD_FIND_IN_FILES: return !workspace.empty();
    case CMD_NAVIGATE_BACK: return !navigationHistory.empty();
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
  const auto loader = [this, id, revision, &rowsFor]() -> std::optional<PickerResults> {
    auto *live = byId(id);
    if (!live || live->rev != revision) return PickerResults{};
    if (live->structureRev == revision) return PickerResults{rowsFor(live->structure.symbols), {}};
    if (live->analysisStatus == AnalysisStatus::TooLarge) return PickerResults{};
    return {};
  };
  auto rows = loader();
  if (!rows) runCheck();
  const auto selected = rows ? pick(tr("File Symbols"), std::move(rows->rows)) : pick(tr("File Symbols"), {}, loader);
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

std::shared_ptr<const workspace_files::FileIndex> App::freshFileIndex() const {
  using namespace std::chrono_literals;
  return std::chrono::steady_clock::now() - quickIndexedAt <= 5s ? indexedFiles : nullptr;
}

void App::quickOpen() {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  std::vector<fs::path> files, recentFiles;
  std::map<fs::path, int> ids;
  for (const auto &recent : settings.recentFiles) {
    if (!workspace_files::relativeTo(recent, workspace).empty()) recentFiles.push_back(recent);
  }
  const std::set<fs::path> recent(recentFiles.begin(), recentFiles.end());
  const auto rowsFor = [&](const workspace_files::FileIndex *index) {
    PickerResults result;
    const auto add = [&](const fs::path &file) {
      const auto [it, inserted] = ids.try_emplace(file, static_cast<int>(files.size()));
      if (inserted) files.push_back(file);
      result.rows.push_back({it->second, u8(file.filename()), u8(file.lexically_relative(workspace))});
    };
    if (index) {
      for (const auto &file : recentFiles)
        if (std::binary_search(index->paths.begin(), index->paths.end(), file)) add(file);
      for (const auto &file : index->paths)
        if (!recent.contains(file)) add(file);
      if (index->incomplete) result.notice = tr("Workspace file list is incomplete");
    }
    return result;
  };
  const auto startScan = [this] {
    quickIndexRoot = workspace;
    cancelQuickIndex = std::make_shared<std::atomic<bool>>(false);
    quickIndex = std::async(std::launch::async, [root = workspace, cancel = cancelQuickIndex] {
      return workspace_files::indexFiles(root, *cancel);
    });
  };
  const auto finishScan = [&]() -> std::optional<PickerResults> {
    if (!quickIndex.valid() || quickIndex.wait_for(0s) != std::future_status::ready) return {};
    auto result = quickIndex.get();
    if (*cancelQuickIndex || quickIndexRoot != workspace) return {};
    indexedFiles = std::make_shared<const workspace_files::FileIndex>(std::move(result));
    quickIndexedAt = Clock::now();
    return rowsFor(indexedFiles.get());
  };
  auto initial = finishScan();
  if (!initial) initial = rowsFor(indexedFiles.get());
  std::function<std::optional<PickerResults>()> loader;
  if (!freshFileIndex()) {
    if (!quickIndex.valid()) startScan();
    loader = [&]() -> std::optional<PickerResults> {
      auto result = finishScan();
      if (!result && !quickIndex.valid()) startScan();
      return result;
    };
  }
  const auto selected = pick(tr("Quick Open"), std::move(initial->rows), loader, true, std::move(initial->notice));
  if (selected && !openFile(files[static_cast<size_t>(*selected)])) quickIndexedAt = {};
}
