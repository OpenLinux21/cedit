#include "icons.hpp"

#include <FL/Fl_PNG_Image.H>

#include <array>
#include <map>
#include <memory>

namespace {
struct Png { const unsigned char *data; int size; };
#include "embedded_icons.inc"

struct CachedIcon {
  std::unique_ptr<Fl_PNG_Image> original;
  std::map<std::pair<int, bool>, std::unique_ptr<Fl_Image>> variants;
};
}

Fl_Image *icon(Icon id, int size, bool disabled) {
  static std::array<CachedIcon, std::size(images)> cache;
  const auto index = static_cast<size_t>(id);
  auto &entry = cache[index];
  if (!entry.original) {
    const auto &png = images[index];
    entry.original = std::make_unique<Fl_PNG_Image>(nullptr, png.data, png.size);
  }
  if (entry.original->fail()) return nullptr;
  if (!disabled && size == entry.original->w()) return entry.original.get();
  auto &scaled = entry.variants[{size, disabled}];
  if (!scaled) {
    scaled.reset(entry.original->copy(size, size));
    if (scaled && disabled) scaled->desaturate();
  }
  return scaled.get();
}

Icon fileIcon(const fs::path &path, SourceLanguage language) {
  if (!path.empty()) {
    const auto ext = lowerAscii(u8(path.extension()));
    if (ext == ".h" || ext == ".hh" || ext == ".hpp" || ext == ".hxx" ||
        ext == ".h++" || ext == ".ipp" || ext == ".inl") return Icon::Header;
    if (path.filename() == "CMakeLists.txt" || path.filename() == "Makefile" ||
        ext == ".cmake" || ext == ".mk") return Icon::Build;
  }
  if (language == SourceLanguage::C) return Icon::C;
  if (language == SourceLanguage::Cpp) return Icon::Cpp;
  return Icon::File;
}

std::optional<Icon> commandIcon(Cmd command) {
  switch (command) {
    case CMD_NEW: case CMD_NEW_CPP: case CMD_TREE_NEW_MENU: return Icon::New;
    case CMD_OPEN: case CMD_WORKSPACE: return Icon::Folder;
    case CMD_SAVE: case CMD_SAVE_AS: case CMD_SAVE_ALL: return Icon::Save;
    case CMD_FIND: case CMD_REPLACE: return Icon::Find;
    case CMD_QUICK_OPEN: case CMD_FILE_SYMBOLS: return Icon::FindFile;
    case CMD_BUILD_PROFILE: case CMD_SELECT_BUILD_CONFIGURATION: case CMD_CONFIGURE_PROJECT:
      return Icon::Configuration;
    case CMD_BUILD_TARGET: return Icon::Target;
    case CMD_BUILD: case CMD_BUILD_LOG: return Icon::Build;
    case CMD_RUN: case CMD_BUILD_RUN: case CMD_DEBUG_CONTINUE: return Icon::Run;
    case CMD_CANCEL_BUILD: case CMD_DEBUG_STOP: return Icon::Stop;
    case CMD_DEBUG_START: case CMD_DEBUG_BREAKPOINT: return Icon::Debug;
    case CMD_DEBUG_PAUSE: return Icon::Pause;
    case CMD_DEBUG_NEXT: case CMD_DEBUG_STEP: return Icon::Step;
    case CMD_DEBUG_FINISH: return Icon::Finish;
    case CMD_PANEL: return Icon::Problems;
    case CMD_TERMINAL: return Icon::Terminal;
    case CMD_CLOSE: return Icon::Close;
    default: return {};
  }
}
