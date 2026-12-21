#pragma once

#include "commands.hpp"
#include "language.hpp"

#include <optional>

class Fl_Image;

enum class Icon {
  Folder, C, Cpp, Header, File, New, Save, Find, Configuration,
  Run, Stop, Debug, Problems, Terminal, Close, Build, Target, Pause, Step, Finish, FindFile
};

// Shared, non-owning widget images. Call only from the UI thread.
Fl_Image *icon(Icon id, int size = 16, bool disabled = false);
Icon fileIcon(const fs::path &path, SourceLanguage language);
std::optional<Icon> commandIcon(Cmd command);
