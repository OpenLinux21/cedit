#include "commands.hpp"

#include "file_io.hpp"
#include "i18n.hpp"

#include <FL/Fl_Menu_Item.H>

#include <algorithm>
#include <charconv>
#include <optional>
#include <set>
#include <string_view>

const std::vector<CommandSpec> &commandSpecs() {
  static const std::vector<CommandSpec> specs{
    {CMD_WORKSPACE, "workspace.open", "&File/Open &Workspace...", FL_CTRL | FL_SHIFT | 'o'},
    {CMD_REFRESH, "workspace.refresh", "&File/&Refresh Tree", FL_F + 5, FL_MENU_DIVIDER},
    {CMD_NEW, "file.new", "&File/&New C File", FL_CTRL | 'n'},
    {CMD_NEW_CPP, "file.newCpp", "&File/New C&++ File", FL_CTRL | FL_SHIFT | 'n'},
    {CMD_OPEN, "file.open", "&File/&Open...", FL_CTRL | 'o'},
    {CMD_QUICK_OPEN, "file.quickOpen", "&File/&Quick Open...", FL_CTRL | 'p', FL_MENU_DIVIDER},
    {CMD_FILE_SYMBOLS, "file.symbols", "&File/File Symbols...", FL_CTRL | FL_ALT | 'o', 0, true},
    {CMD_SAVE, "file.save", "&File/&Save", FL_CTRL | 's', 0, true},
    {CMD_SAVE_AS, "file.saveAs", "&File/Save &As...", FL_CTRL | FL_SHIFT | 's', 0, true},
    {CMD_SAVE_ALL, "file.saveAll", "&File/Save A&ll", FL_CTRL | FL_ALT | 's', FL_MENU_DIVIDER, true},
    {CMD_CLOSE, "file.close", "&File/&Close Tab", FL_CTRL | 'w', 0, true},
    {CMD_QUIT, "app.quit", "&File/E&xit", FL_CTRL | 'q'},
    {CMD_UNDO, "edit.undo", "&Edit/&Undo", FL_CTRL | 'z', 0, true},
    {CMD_REDO, "edit.redo", "&Edit/&Redo", FL_CTRL | 'y', FL_MENU_DIVIDER, true},
    {CMD_CUT, "edit.cut", "&Edit/Cu&t", FL_CTRL | 'x', 0, true},
    {CMD_COPY, "edit.copy", "&Edit/&Copy", FL_CTRL | 'c', 0, true},
    {CMD_PASTE, "edit.paste", "&Edit/&Paste", FL_CTRL | 'v', 0, true},
    {CMD_SELECT_ALL, "edit.selectAll", "&Edit/Select &All", FL_CTRL | 'a', FL_MENU_DIVIDER, true},
    {CMD_FIND, "edit.find", "&Edit/&Find...", FL_CTRL | 'f', 0, true},
    {CMD_FIND_IN_FILES, "edit.findInFiles", "&Edit/Find in Files...", FL_CTRL | FL_ALT | 'f'},
    {CMD_TOGGLE_FOLD, "editor.toggleFold", "&Edit/Toggle Code Fold", FL_CTRL | FL_SHIFT | (FL_F + 12), 0, true},
    {CMD_REPLACE, "edit.replace", "&Edit/&Replace...", FL_CTRL | 'h', 0, true},
    {CMD_GOTO, "edit.goto", "&Edit/&Go to Line...", FL_CTRL | 'g', FL_MENU_DIVIDER, true},
    {CMD_DEFINITION, "editor.definition", "&Edit/Go to Definition", FL_F + 12, 0, true},
    {CMD_NAVIGATE_BACK, "editor.navigateBack", "&Edit/Go Back", FL_ALT | FL_Left, FL_MENU_DIVIDER},
    {CMD_PREFERENCES, "app.preferences", "&Edit/&Settings...", FL_CTRL | ','},
    {CMD_WRAP, "view.wrap", "&View/&Word Wrap", 0, 0, false, false},
    {CMD_PANEL, "view.problems", "&View/&Problems Panel", FL_CTRL | 'j', FL_MENU_TOGGLE},
    {CMD_TERMINAL, "terminal.toggle", "&View/&Terminal", FL_CTRL | '`', FL_MENU_TOGGLE},
    {CMD_FOCUS, "view.nextPane", "&View/Focus &Next Pane", FL_F + 6},
    {CMD_FOCUS_BACK, "view.previousPane", "&View/Focus P&revious Pane", FL_SHIFT | (FL_F + 6)},
    {CMD_SMALLER_TREE, "view.narrowTree", "&View/Layout/Narrow File Tree", 0},
    {CMD_LARGER_TREE, "view.widenTree", "&View/Layout/Widen File Tree", 0},
    {CMD_SMALLER_PANEL, "view.shrinkProblems", "&View/Layout/Shrink Problems Panel", 0},
    {CMD_LARGER_PANEL, "view.growProblems", "&View/Layout/Enlarge Problems Panel", 0},
    {CMD_NEXT_TAB, "view.nextTab", "&View/Next &Tab", FL_CTRL | FL_Tab, 0, true},
    {CMD_PREV_TAB, "view.previousTab", "&View/Previous Ta&b", FL_CTRL | FL_SHIFT | FL_Tab, FL_MENU_DIVIDER, true},
    {CMD_ZOOM_IN, "view.zoomIn", "&View/Zoom &In", FL_CTRL | '+'},
    {CMD_ZOOM_OUT, "view.zoomOut", "&View/Zoom &Out", FL_CTRL | '-'},
    {CMD_ZOOM_RESET, "view.zoomReset", "&View/Reset &Zoom", FL_CTRL | '0'},
    {CMD_PALETTE, "app.commandPalette", "&Tools/Command &Palette...", FL_CTRL | FL_SHIFT | 'p'},
    {CMD_CHECK, "analysis.check", "&Tools/&Check Syntax", FL_F + 7, 0, true},
    {CMD_NEXT_PROBLEM, "analysis.nextProblem", "&Tools/&Next Problem", FL_F + 8, 0, true},
    {CMD_PREV_PROBLEM, "analysis.previousProblem", "&Tools/P&revious Problem", FL_SHIFT | (FL_F + 8), 0, true},
    {CMD_COPY_PROBLEM, "analysis.copyProblem", "Problems/Copy Diagnostic", 0, 0, true, false},
    {CMD_PROBLEM_DETAILS, "analysis.problemDetails", "Problems/View Details", 0, 0, true, false},
    {CMD_DATABASE, "analysis.compilationDirectory", "&Tools/&Compilation Database...", 0, 0, false, false},
    {CMD_BUILD_PROFILE, "project.buildProfile", "&Project/Build &Configuration...", 0},
    {CMD_SELECT_BUILD_CONFIGURATION, "project.selectBuildConfiguration", "&Project/Select Build Configuration...", 0},
    {CMD_BUILD_TARGET, "project.target", "&Project/Build &Target...", 0},
    {CMD_PROJECT_INFO, "project.model", "&Project/Project &Structure...", 0},
    {CMD_CONFIGURE_PROJECT, "project.configure", "&Project/&Configure or Enumerate Targets", 0},
    {CMD_BUILD, "project.build", "&Project/&Build", FL_F + 9},
    {CMD_CAPTURE_DATABASE, "project.captureDatabase", "&Project/Refresh Compilation &Database", 0},
    {CMD_BUILD_LOG, "project.log", "&Project/Task &Log", 0},
    {CMD_CANCEL_BUILD, "project.cancel", "&Project/Cancel Tas&k", 0},
    {CMD_RUN_PROFILE, "project.runProfile", "&Project/&Run Profiles...", 0},
    {CMD_RUN, "project.run", "&Project/Run Without Building", 0},
    {CMD_BUILD_RUN, "project.buildRun", "&Project/Build and Run", FL_CTRL | (FL_F + 9)},
    {CMD_DEBUG_START, "debug.start", "&Debug/Build and &Debug", FL_SHIFT | (FL_F + 9)},
    {CMD_DEBUG_CONTINUE, "debug.continue", "&Debug/&Continue", FL_CTRL | (FL_F + 10)},
    {CMD_DEBUG_PAUSE, "debug.pause", "&Debug/&Pause", 0},
    {CMD_DEBUG_NEXT, "debug.next", "&Debug/Step &Over", FL_F + 10},
    {CMD_DEBUG_STEP, "debug.step", "&Debug/Step &Into", FL_F + 11},
    {CMD_DEBUG_FINISH, "debug.finish", "&Debug/Step O&ut", FL_SHIFT | (FL_F + 11)},
    {CMD_DEBUG_STOP, "debug.stop", "&Debug/&Stop Debugging", 0},
    {CMD_DEBUG_BREAKPOINT, "debug.breakpoint", "&Debug/&Toggle Breakpoint", FL_CTRL | (FL_F + 8), 0, true},
    {CMD_DEBUG_BREAKPOINTS, "debug.breakpoints", "&Debug/&Breakpoints...", 0},
    {CMD_DEBUG_INSPECT, "debug.inspect", "&Debug/Call Stac&k and Locals...", 0},
    {CMD_FONT, "view.font", "&Tools/Select &Font...", FL_CTRL | FL_SHIFT | 'f', 0, false, false},
    {CMD_LANGUAGE, "app.language", "&Tools/Interface &Language...", 0, 0, false, false},
    {CMD_REBIND, "app.rebind", "&Tools/Change &Shortcut...", 0, 0, false, false},
    {CMD_KEYS, "help.shortcuts", "&Help/&Keyboard Shortcuts", FL_F + 1},
    {CMD_ABOUT, "help.about", "&Help/&About", 0},
    {CMD_TREE_NEW_MENU, "tree.new", "File Tree/New", FL_ALT | FL_Insert, 0, false, false},
    {CMD_TREE_NEW_FILE, "tree.newFile", "File Tree/New/File", 0, 0, false, false},
    {CMD_TREE_NEW_DIRECTORY, "tree.newDirectory", "File Tree/New/Directory", 0, 0, false, false},
    {CMD_TREE_NEW_C, "tree.newC", "File Tree/New/C Source (.c)", 0, 0, false, false},
    {CMD_TREE_NEW_CPP, "tree.newCpp", "File Tree/New/C++ Source (.cpp)", 0, 0, false, false},
    {CMD_TREE_NEW_H, "tree.newHeader", "File Tree/New/C Header (.h)", 0, 0, false, false},
    {CMD_TREE_NEW_HPP, "tree.newCppHeader", "File Tree/New/C++ Header (.hpp)", 0, 0, false, false},
    {CMD_TREE_RENAME, "tree.rename", "File Tree/Rename…", FL_F + 2, 0, false, false},
    {CMD_TREE_DELETE, "tree.delete", "File Tree/Delete…", FL_Delete, 0, false, false},
    {CMD_TREE_COPY, "tree.copy", "File Tree/Copy", 0, 0, false, false},
    {CMD_TREE_CUT, "tree.cut", "File Tree/Cut", 0, 0, false, false},
    {CMD_TREE_PASTE, "tree.paste", "File Tree/Paste", 0, 0, false, false},
    {CMD_TREE_ABSOLUTE, "tree.copyAbsolutePath", "File Tree/Copy Absolute Path", 0, 0, false, false},
    {CMD_TREE_RELATIVE, "tree.copyRelativePath", "File Tree/Copy Relative Path", 0, 0, false, false},
    {CMD_TREE_REVEAL, "tree.reveal", "File Tree/Show in File Manager", 0, 0, false, false},
    {CMD_TREE_TERMINAL, "tree.terminal", "File Tree/Open Terminal Here", 0, 0, false, false},
    {CMD_TERMINAL_NEW, "terminal.new", "&Terminal/New Terminal", 0},
    {CMD_TERMINAL_SHELL, "terminal.shell", "&Terminal/Choose Shell", 0},
    {CMD_TERMINAL_RENAME, "terminal.rename", "&Terminal/Rename Terminal", 0},
    {CMD_TERMINAL_RESTART, "terminal.restart", "&Terminal/Restart Terminal", 0},
    {CMD_TERMINAL_CLOSE, "terminal.close", "&Terminal/Close Terminal", 0},
    {CMD_TERMINAL_CLEAR, "terminal.clear", "&Terminal/Clear Terminal", 0},
    {CMD_TERMINAL_COLLAPSE, "terminal.collapse", "&Terminal/Collapse Terminal", 0},
    {CMD_TERMINAL_MAXIMIZE, "terminal.maximize", "&Terminal/Toggle Terminal Maximized", 0},
    {CMD_TERMINAL_HIDE, "terminal.hide", "&Terminal/Hide Terminal", 0},
    {CMD_TERMINAL_COPY, "terminal.copy", "&Terminal/Copy Terminal Selection", FL_CTRL | FL_SHIFT | 'c', 0, false, false, true},
    {CMD_TERMINAL_PASTE, "terminal.paste", "&Terminal/Paste into Terminal", FL_CTRL | FL_SHIFT | 'v', 0, false, false, true},
    {CMD_TERMINAL_FIND, "terminal.find", "&Terminal/Search Terminal History", FL_CTRL | FL_SHIFT | 'f', 0, false, false, true},
    {CMD_TERMINAL_NEXT, "terminal.next", "&Terminal/Next Terminal", FL_CTRL | FL_SHIFT | FL_Page_Down, 0, false, false, true},
    {CMD_TERMINAL_PREVIOUS, "terminal.previous", "&Terminal/Previous Terminal", FL_CTRL | FL_SHIFT | FL_Page_Up, 0, false, false, true},
    {CMD_TERMINAL_ZOOM_IN, "terminal.zoomIn", "&Terminal/Increase Terminal Font Size", FL_CTRL | '+', 0, false, false, true},
    {CMD_TERMINAL_ZOOM_OUT, "terminal.zoomOut", "&Terminal/Decrease Terminal Font Size", FL_CTRL | '-', 0, false, false, true},
    {CMD_TERMINAL_ZOOM_RESET, "terminal.zoomReset", "&Terminal/Reset Terminal Font Size", FL_CTRL | '0', 0, false, false, true}
  };
  return specs;
}

std::string commandLabel(const CommandSpec &spec) {
  std::string label = tr(spec.menuPath);
  label.erase(0, label.find_last_of('/') + 1);
  const auto mnemonic = label.find("(&");
  if (mnemonic != label.npos && mnemonic + 3 < label.size() && label[mnemonic + 3] == ')')
    label.erase(mnemonic, 4);
  label.erase(std::remove(label.begin(), label.end(), '&'), label.end());
  return label;
}

namespace {
std::optional<Fl_Shortcut> parseShortcut(std::string text) {
  text = lowerAscii(text);
  if (text == "none") return 0;
  Fl_Shortcut flags = 0;
  size_t start = 0;
  for (;;) {
    const auto plus = text.find('+', start);
    if (plus == std::string::npos) break;
    const auto part = std::string_view(text).substr(start, plus - start);
    if (part == "ctrl") flags |= FL_CTRL;
    else if (part == "shift") flags |= FL_SHIFT;
    else if (part == "alt") flags |= FL_ALT;
    else if (part == "meta") flags |= FL_META;
    else return {};
    start = plus + 1;
  }
  const std::string_view key = std::string_view(text).substr(start);
  if (key.size() >= 2 && key.front() == 'f') {
    int number = 0;
    const auto parsed = std::from_chars(key.data() + 1, key.data() + key.size(), number);
    if (parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size() && number >= 1 && number <= 35)
      return flags | (FL_F + number);
  }
  if (key == "delete") return flags | FL_Delete;
  if (key == "insert") return flags | FL_Insert;
  if (key == "pageup") return flags | FL_Page_Up;
  if (key == "pagedown") return flags | FL_Page_Down;
  if (!(flags & (FL_CTRL | FL_ALT | FL_META))) return {}; // keep ordinary typing available
  if (key.size() == 1 && key.front() > ' ' && key.front() < '\x7f') return flags | key.front();
  if (key == "tab") return flags | FL_Tab;
  if (key == "space") return flags | ' ';
  if (key == "plus") return flags | '+';
  if (key == "minus") return flags | '-';
  return {};
}
}

Fl_Shortcut CommandBindings::shortcut(Cmd command) const { return keys.at(command); }

bool CommandBindings::rebind(Cmd command, const std::string &text, std::string &error) {
  const auto &specs = commandSpecs();
  auto selected = std::find_if(specs.begin(), specs.end(), [command](const auto &spec) {
    return spec.command == command;
  });
  if (selected == specs.end()) return false;
  const auto desired = text.empty() ? std::optional<Fl_Shortcut>(selected->shortcut) : parseShortcut(text);
  if (!desired) {
    error = tr("Invalid shortcut. Use Ctrl+K, Alt+Shift+K, F9, or None.");
    return false;
  }
  for (const auto &spec : specs) {
    const bool sharedScope = spec.terminalOnly == selected->terminalOnly ||
                             spec.command == CMD_TERMINAL || command == CMD_TERMINAL;
    if (*desired && sharedScope && spec.command != command && shortcut(spec.command) == *desired) {
      error = message("Shortcut already used by {0}.", {commandLabel(spec)});
      return false;
    }
  }
  keys[command] = *desired;
  return true;
}

void CommandBindings::load(const std::map<std::string, std::string> &overrides) {
  warnings.clear();
  std::set<Cmd> customized;
  for (const auto &spec : commandSpecs()) {
    keys[spec.command] = spec.shortcut;
    const auto it = overrides.find(spec.id);
    if (it == overrides.end() || it->second.empty()) continue;
    const auto key = parseShortcut(it->second);
    if (!key) {
      warnings += message("{0}: invalid shortcut.", {commandLabel(spec)}) + '\n';
    } else if (*key != spec.shortcut) {
      keys[spec.command] = *key;
      customized.insert(spec.command);
    }
  }
  // Resolve the complete set, so one command can reuse a key freed by a different override.
  for (;;) {
    std::map<std::pair<Fl_Shortcut, bool>, const CommandSpec *> used;
    bool restored = false;
    for (const auto &spec : commandSpecs()) {
      const auto key = shortcut(spec.command);
      if (!key) continue;
      if (spec.command == CMD_TERMINAL) used.emplace(std::make_pair(key, true), &spec);
      const auto [it, inserted] = used.emplace(std::make_pair(key, spec.terminalOnly), &spec);
      if (inserted) continue;
      const auto *loser = customized.count(spec.command) || !customized.count(it->second->command)
                          ? &spec : it->second;
      const auto *owner = loser == &spec ? it->second : &spec;
      warnings += message("{0}: shortcut already used by {1}.",
                          {commandLabel(*loser), commandLabel(*owner)}) + '\n';
      keys[loser->command] = customized.erase(loser->command) ? loser->shortcut : 0;
      restored = true;
      break;
    }
    if (!restored) break;
  }
}
