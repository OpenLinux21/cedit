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
  CMD_LANGUAGE, CMD_REBIND, CMD_NEW_CPP, CMD_PREFERENCES
};

struct CommandSpec {
  Cmd command;
  const char *id;
  const char *menuPath;
  Fl_Shortcut shortcut;
  int flags = 0;
  bool needsDocument = false;
  bool showInMenu = true;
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
