#pragma once

#include "pty_process.hpp"

#include <deque>
#include <memory>
#include <vterm.h>

namespace terminal {

using LineNumber = std::int64_t;

struct Cell {
  VTermScreenCell glyph{};
  std::shared_ptr<const std::string> link;
};

struct Position {
  LineNumber line = 0;
  int column = 0;
  bool operator<(const Position &other) const {
    return line < other.line || (line == other.line && column < other.column);
  }
};

std::string cellText(const VTermScreenCell &cell);

class TerminalSession {
public:
  TerminalSession(std::filesystem::path directory, std::string shell, std::function<void()> changed);
  ~TerminalSession();

  std::string start(const TerminalSettings &settings);
  std::unique_ptr<PtyProcess> stop();
  void resize(TerminalSize size);
  void configure(const TerminalSettings &settings, std::uint32_t foreground, std::uint32_t background);
  void clear();
  void key(VTermKey key, VTermModifier modifiers);
  void character(std::uint32_t codepoint, VTermModifier modifiers);
  bool paste(std::string_view text);
  void mouse(int row, int column, int button, bool pressed, VTermModifier modifiers);
  void focus(bool focused);

  LineNumber firstLine() const { return alternate ? 0 : screenTop - static_cast<LineNumber>(history.size()); }
  LineNumber screenLine() const { return alternate ? 0 : screenTop; }
  int rows() const { return dimensions.rows; }
  int columns() const { return dimensions.columns; }
  int lineWidth(LineNumber line) const;
  Cell cell(Position pos) const;
  bool wraps(LineNumber line) const;
  VTermColor rgb(VTermColor color) const;

  VTermPos cursor() const;
  bool cursorVisible = true, cursorBlink = false, alternate = false;
  int cursorShape = VTERM_PROP_CURSORSHAPE_BLOCK, mouseMode = VTERM_PROP_MOUSE_NONE;
  bool running = false;
  std::string title, name, cwd;
  std::optional<int> status;
  VTermRect takeDamage();

private:
  struct Line {
    std::vector<VTermScreenCell> glyphs;
    std::vector<std::shared_ptr<const std::string>> links;
    bool continuation;
    size_t bytes() const;
  };

  static int damage(VTermRect rect, void *data);
  static int move(VTermRect dest, VTermRect source, void *data);
  static int moveCursor(VTermPos pos, VTermPos old, int visible, void *data);
  static int property(VTermProp prop, VTermValue *value, void *data);
  static int pushLine(int count, const VTermScreenCell *cells, void *data);
  static int popLine(int count, VTermScreenCell *cells, void *data);
  static int clearHistory(void *data);
  static int osc(int command, VTermStringFragment fragment, void *data);
  void append(std::string_view bytes);
  void dirty(VTermRect rect);
  void dirtyAll();
  void trimHistory();
  const Line *historyLine(LineNumber line) const;
  void reset();
  void updateString(std::string &text, VTermStringFragment fragment, bool &overflow);

  std::filesystem::path directory;
  std::string shell;
  std::function<void()> changed;
  std::unique_ptr<PtyProcess> process;
  std::unique_ptr<VTerm, decltype(&vterm_free)> term{nullptr, vterm_free};
  VTermScreen *screen = nullptr;
  VTermState *state = nullptr;
  TerminalSize dimensions;
  VTermRect damaged{};
  std::deque<Line> history;
  size_t historyBytes = 0;
  LineNumber screenTop = 0;
  int historyLimit = 4000, historyPushRow = 0;
  std::uint32_t foreground = 0x222832, background = 0xf7f8fa;
  bool resizing = false;
  bool titleOverflow = false, oscOverflow = false;
  std::string titleBuffer, oscBuffer;
  std::shared_ptr<const std::string> activeLink;
  std::shared_ptr<size_t> linkBytes = std::make_shared<size_t>(0);
  // libvterm 0.3 does not store OSC 8 attributes. Keep them alongside its grids.
  std::array<std::vector<std::shared_ptr<const std::string>>, 2> links;
  std::string encodedPaste;
  bool encodingPaste = false;
};

} // namespace terminal
