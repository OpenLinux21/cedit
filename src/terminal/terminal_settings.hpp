#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace terminal {

struct TerminalSettings {
  enum Theme { FollowIDE, Light, Dark };
  enum Cursor { Block, Bar, Underline };
  enum Scrollbar { Standard, Thin, Hidden };

  std::string font, shell;
  std::vector<std::string> arguments;
  std::map<std::string, std::string> environment;
  int fontSize = 14, lineSpacing = 0, characterSpacing = 0;
  int padding = 6, history = 4000;
  Theme theme = FollowIDE;
  Cursor cursor = Block;
  Scrollbar scrollbar = Standard;
  bool blink = false;
  std::optional<std::uint32_t> foreground, background, cursorColor, selection;
  std::array<std::optional<std::uint32_t>, 16> palette{};
};

} // namespace terminal
