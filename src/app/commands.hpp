#pragma once

#include <FL/Enumerations.H>

#include <map>
#include <string>
#include <vector>

enum Cmd {
  CMD_WORKSPACE, CMD_REFRESH, CMD_NEW, CMD_OPEN, CMD_SAVE, CMD_SAVE_AS, CMD_SAVE_ALL, CMD_CLOSE,
  CMD_QUIT, CMD_UNDO, CMD_REDO, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_SELECT_ALL, CMD_FIND,
  CMD_REPLACE, CMD_GOTO, CMD_WRAP, CMD_PANEL, CMD_NEXT_TAB, CMD_PREV_TAB, CMD_ZOOM_IN,
  CMD_ZOOM_OUT, CMD_ZOOM_RESET, CMD_CHECK, CMD_FONT, CMD_KEYS, CMD_ABOUT,
  CMD_PALETTE, CMD_QUICK_OPEN, CMD_NEXT_PROBLEM, CMD_PREV_PROBLEM, CMD_FOCUS, CMD_FOCUS_BACK,
  CMD_SMALLER_TREE, CMD_LARGER_TREE, CMD_SMALLER_PANEL, CMD_LARGER_PANEL, CMD_DATABASE,
  CMD_LANGUAGE, CMD_REBIND, CMD_NEW_CPP, CMD_PREFERENCES,
  CMD_BUILD_PROFILE, CMD_BUILD_TARGET, CMD_PROJECT_INFO, CMD_CONFIGURE_PROJECT, CMD_BUILD,
  CMD_CAPTURE_DATABASE, CMD_BUILD_LOG, CMD_CANCEL_BUILD, CMD_RUN_PROFILE, CMD_RUN, CMD_BUILD_RUN,
  CMD_DEBUG_START, CMD_DEBUG_CONTINUE, CMD_DEBUG_PAUSE, CMD_DEBUG_NEXT, CMD_DEBUG_STEP,
  CMD_DEBUG_FINISH, CMD_DEBUG_STOP, CMD_DEBUG_BREAKPOINT, CMD_DEBUG_INSPECT, CMD_DEBUG_BREAKPOINTS,
  CMD_TREE_NEW_MENU, CMD_TREE_NEW_FILE, CMD_TREE_NEW_DIRECTORY, CMD_TREE_NEW_C, CMD_TREE_NEW_CPP,
  CMD_TREE_NEW_H, CMD_TREE_NEW_HPP, CMD_TREE_RENAME, CMD_TREE_DELETE, CMD_TREE_COPY, CMD_TREE_CUT,
  CMD_TREE_PASTE, CMD_TREE_ABSOLUTE, CMD_TREE_RELATIVE, CMD_TREE_REVEAL, CMD_TREE_TERMINAL,
  CMD_TERMINAL, CMD_TERMINAL_NEW, CMD_TERMINAL_SHELL, CMD_TERMINAL_RENAME,
  CMD_TERMINAL_RESTART, CMD_TERMINAL_CLOSE, CMD_TERMINAL_CLEAR, CMD_TERMINAL_COLLAPSE,
  CMD_TERMINAL_MAXIMIZE, CMD_TERMINAL_HIDE, CMD_TERMINAL_COPY, CMD_TERMINAL_PASTE,
  CMD_TERMINAL_FIND, CMD_TERMINAL_NEXT, CMD_TERMINAL_PREVIOUS, CMD_TERMINAL_ZOOM_IN,
  CMD_TERMINAL_ZOOM_OUT, CMD_TERMINAL_ZOOM_RESET,
  CMD_COPY_PROBLEM, CMD_PROBLEM_DETAILS, CMD_SELECT_BUILD_CONFIGURATION
};

inline bool treeCommand(Cmd command) { return command >= CMD_TREE_NEW_MENU && command <= CMD_TREE_TERMINAL; }
inline bool terminalCommand(Cmd command) { return command >= CMD_TERMINAL && command <= CMD_TERMINAL_ZOOM_RESET; }

struct CommandSpec {
  Cmd command;
  const char *id;
  const char *menuPath;
  Fl_Shortcut shortcut;
  int flags = 0;
  bool needsDocument = false;
  bool showInMenu = true;
  bool terminalOnly = false;
};

const std::vector<CommandSpec> &commandSpecs();
std::string commandLabel(const CommandSpec &spec);

class CommandBindings {
public:
  void load(const std::map<std::string, std::string> &overrides);
  Fl_Shortcut shortcut(Cmd command) const;
  const std::string &issues() const { return warnings; }
  // An empty string restores the default; "None" removes it.
  bool rebind(Cmd command, const std::string &text, std::string &error);

private:
  std::map<Cmd, Fl_Shortcut> keys;
  std::string warnings;
};
