#include "terminal_session.hpp"

#include "i18n.hpp"

#include <FL/fl_utf8.h>
#include <algorithm>
#include <charconv>
#include <limits>

namespace terminal {
namespace {

constexpr auto continuationCell = std::numeric_limits<std::uint32_t>::max();
constexpr size_t historyBudget = 32 * 1024 * 1024;
constexpr size_t stringLimit = 2048;
constexpr size_t linkBudget = 1024 * 1024;

constexpr std::array<std::uint32_t, 16> darkPalette{
    0x24272e, 0xf07178, 0xa6cc70, 0xffcb6b, 0x82aaff, 0xc792ea, 0x89ddff, 0xd6deeb,
    0x65738a, 0xff8b92, 0xb9e782, 0xffdd94, 0xa6c8ff, 0xe7b3ff, 0xabf0ff, 0xffffff};
constexpr std::array<std::uint32_t, 16> lightPalette{
    0x252a32, 0xa8222c, 0x416500, 0x805600, 0x2353a2, 0x823c9c, 0x006a79, 0xc4cad3,
    0x596373, 0xbf3540, 0x51810b, 0x946000, 0x3267be, 0x9a48b6, 0x007e88, 0xe7eaf0};

VTermColor color(std::uint32_t rgb) {
  VTermColor result{};
  vterm_color_rgb(&result, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  return result;
}

bool safeText(std::string_view value) {
  return std::none_of(value.begin(), value.end(), [](unsigned char ch) {
    return ch < 0x20 || ch == 0x7f;
  });
}

std::string location(std::string_view uri) {
  std::string decoded;
  for (size_t i = 7; i < uri.size(); ++i) {
    if (uri[i] == '%' && i + 2 < uri.size()) {
      unsigned byte = 0;
      const auto end = uri.data() + i + 3;
      const auto parsed = std::from_chars(uri.data() + i + 1, end, byte, 16);
      if (parsed.ec == std::errc{} && parsed.ptr == end && byte >= 0x20 && byte != 0x7f) {
        decoded += static_cast<char>(byte);
        i += 2;
        continue;
      }
    }
    decoded += uri[i];
  }
  const auto separator = decoded.find('/');
  if (!separator) return decoded;
  if (separator == decoded.npos) return {};
  return decoded.substr(0, separator) + ':' + decoded.substr(separator);
}

} // namespace

std::string cellText(const VTermScreenCell &cell) {
  if (!cell.chars[0]) return " ";
  if (cell.chars[0] == continuationCell) return {};
  std::string text;
  for (const auto codepoint : cell.chars) {
    if (!codepoint) break;
    char bytes[8];
    text.append(bytes, fl_utf8encode(codepoint, bytes));
  }
  return text;
}

TerminalSession::TerminalSession(std::filesystem::path dir, std::string selection,
                                 std::function<void()> notify)
    : directory(std::move(dir)), shell(std::move(selection)), changed(std::move(notify)) {
  reset();
}

TerminalSession::~TerminalSession() = default;

void TerminalSession::reset() {
  history.clear();
  historyBytes = 0;
  screenTop = 0;
  alternate = false;
  status.reset();
  activeLink.reset();
  title.clear();
  cwd = directory.native();
  for (auto &grid : links) grid.clear();

  term.reset(vterm_new(dimensions.rows, dimensions.columns));
  vterm_set_utf8(term.get(), 1);
  screen = vterm_obtain_screen(term.get());
  state = vterm_obtain_state(term.get());
  static const VTermScreenCallbacks callbacks{
      damage, move, moveCursor, property, nullptr, nullptr, pushLine, popLine, clearHistory};
  static const VTermStateFallbacks fallbacks{nullptr, nullptr, osc, nullptr, nullptr, nullptr, nullptr};
  vterm_screen_set_callbacks(screen, &callbacks, this);
  vterm_screen_set_unrecognised_fallbacks(screen, &fallbacks, this);
  // No selection callbacks: OSC 52 can neither write nor query the desktop clipboard.
  vterm_screen_enable_altscreen(screen, 1);
  vterm_screen_enable_reflow(screen, true);
  vterm_output_set_callback(term.get(), [](const char *bytes, size_t count, void *data) {
    auto &session = *static_cast<TerminalSession *>(data);
    if (session.encodingPaste) session.encodedPaste.append(bytes, count);
    else if (session.process) session.process->send({bytes, count});
  }, this);
  vterm_screen_reset(screen, 1);
  cursorVisible = true;
  cursorBlink = false;
  mouseMode = VTERM_PROP_MOUSE_NONE;
}

std::string TerminalSession::start(const TerminalSettings &settings) {
  reset();
  configure(settings, foreground, background);
  auto launch = settings;
  if (!shell.empty()) {
    if (shell != settings.shell) launch.arguments.clear();
    launch.shell = shell;
  }
  process = std::make_unique<PtyProcess>();
  const auto error = process->start(launch, directory, dimensions,
      [this](std::string_view bytes) { append(bytes); }, [this](int code) {
        running = false;
        status = code;
        changed();
      });
  running = error.empty();
  if (!running) status = 127;
  dirtyAll();
  changed();
  return error;
}

std::unique_ptr<PtyProcess> TerminalSession::stop() {
  running = false;
  if (process) process->stop();
  return std::move(process);
}

void TerminalSession::resize(TerminalSize size) {
  if (size == dimensions) return;
  if (size.rows != rows() || size.columns != columns()) {
    // Reflow is internal to libvterm and doesn't expose the old-to-new cell map.
    // Scrollback links retain their coordinates; discard annotations on the reflowed grids.
    historyPushRow = 0;
    resizing = true;
    vterm_set_size(term.get(), size.rows, size.columns);
    resizing = false;
    for (auto &grid : links) grid.clear();
  }
  dimensions = size;
  if (process) process->resize(size);
  dirtyAll();
}

void TerminalSession::configure(const TerminalSettings &settings, std::uint32_t fg, std::uint32_t bg) {
  foreground = fg;
  background = bg;
  historyLimit = settings.history;
  trimHistory();
  const auto fgColor = color(fg), bgColor = color(bg);
  vterm_screen_set_default_colors(screen, &fgColor, &bgColor);
  const auto &palette = ((bg >> 16 & 255) + (bg >> 8 & 255) + (bg & 255) < 384)
                           ? darkPalette : lightPalette;
  for (int i = 0; i < 16; ++i) {
    const auto entry = color(settings.palette[i].value_or(palette[i]));
    vterm_state_set_palette_color(state, i, &entry);
  }
  cursorShape = settings.cursor == TerminalSettings::Bar ? VTERM_PROP_CURSORSHAPE_BAR_LEFT :
                settings.cursor == TerminalSettings::Underline ? VTERM_PROP_CURSORSHAPE_UNDERLINE :
                VTERM_PROP_CURSORSHAPE_BLOCK;
  cursorBlink = settings.blink;
  dirtyAll();
}

void TerminalSession::clear() {
  // Clear the display and scrollback without resetting the running program's terminal modes.
  append("\x1b[H\x1b[2J\x1b[3J");
}

void TerminalSession::append(std::string_view bytes) {
  vterm_input_write(term.get(), bytes.data(), bytes.size());
  vterm_screen_flush_damage(screen);
  changed();
}

void TerminalSession::key(VTermKey key, VTermModifier modifiers) {
  vterm_keyboard_key(term.get(), key, modifiers);
}

void TerminalSession::character(std::uint32_t codepoint, VTermModifier modifiers) {
  vterm_keyboard_unichar(term.get(), codepoint, modifiers);
}

bool TerminalSession::paste(std::string_view text) {
  if (!process || !running || text.size() > 1024 * 1024 - 16) return false;
  encodedPaste.clear();
  encodingPaste = true;
  vterm_keyboard_start_paste(term.get());
  // Don't let pasted control bytes terminate bracketed paste or act as keystrokes.
  for (size_t i = 0; i < text.size(); ++i) {
    const auto ch = static_cast<unsigned char>(text[i]);
    if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
    if (ch == '\n' || ch == '\r') encodedPaste += '\r';
    else if (ch == '\t' || (ch >= 0x20 && ch != 0x7f)) encodedPaste += static_cast<char>(ch);
  }
  vterm_keyboard_end_paste(term.get());
  encodingPaste = false;
  return process->send(encodedPaste);
}

void TerminalSession::mouse(int row, int column, int button, bool pressed, VTermModifier modifiers) {
  vterm_mouse_move(term.get(), row, column, modifiers);
  if (button) vterm_mouse_button(term.get(), button, pressed, modifiers);
}

void TerminalSession::focus(bool focused) {
  if (focused) vterm_state_focus_in(state);
  else vterm_state_focus_out(state);
}

VTermRect TerminalSession::takeDamage() {
  const auto result = damaged;
  damaged = {};
  return result;
}

void TerminalSession::dirty(VTermRect rect) {
  if (!damaged.end_row) damaged = rect;
  else {
    damaged.start_row = std::min(rect.start_row, damaged.start_row);
    damaged.end_row = std::max(rect.end_row, damaged.end_row);
    damaged.start_col = std::min(rect.start_col, damaged.start_col);
    damaged.end_col = std::max(rect.end_col, damaged.end_col);
  }
}

void TerminalSession::dirtyAll() {
  dirty({0, rows(), 0, columns()});
}

int TerminalSession::damage(VTermRect rect, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  self.dirty(rect);
  auto &grid = self.links[self.alternate];
  if (self.resizing || (grid.empty() && !self.activeLink)) return 1;
  if (grid.empty()) grid.resize(self.rows() * self.columns());
  const bool glyphDamage = rect.end_row - rect.start_row == 1 && rect.end_col - rect.start_col <= 2;
  for (int row = rect.start_row; row < rect.end_row; ++row) {
    for (int col = rect.start_col; col < rect.end_col; ++col) {
      VTermScreenCell cell{};
      vterm_screen_get_cell(self.screen, {row, col}, &cell);
      auto &link = grid[row * self.columns() + col];
      if (!cell.chars[0]) link.reset();
      else if (glyphDamage) link = self.activeLink;
    }
  }
  return 1;
}

int TerminalSession::move(VTermRect dest, VTermRect source, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  auto &grid = self.links[self.alternate];
  if (!grid.empty() && !self.resizing) {
    const auto moveCell = [](VTermPos target, VTermPos from, void *data) {
      auto &self = *static_cast<TerminalSession *>(data);
      auto &grid = self.links[self.alternate];
      grid[target.row * self.columns() + target.col] = grid[from.row * self.columns() + from.col];
    };
    vterm_copy_cells(dest, source, moveCell, data);
  }
  self.historyPushRow = 0;
  self.dirty(dest);
  return 1;
}

int TerminalSession::moveCursor(VTermPos pos, VTermPos old, int visible, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  self.cursorVisible = visible;
  self.dirty({std::min(pos.row, old.row), std::max(pos.row, old.row) + 1, 0, self.columns()});
  return 1;
}

int TerminalSession::property(VTermProp prop, VTermValue *value, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  switch (prop) {
    case VTERM_PROP_CURSORVISIBLE: self.cursorVisible = value->boolean; break;
    case VTERM_PROP_CURSORBLINK: self.cursorBlink = value->boolean; break;
    case VTERM_PROP_CURSORSHAPE: self.cursorShape = value->number; break;
    case VTERM_PROP_ALTSCREEN: self.alternate = value->boolean; break;
    case VTERM_PROP_MOUSE: self.mouseMode = value->number; break;
    case VTERM_PROP_TITLE:
      self.updateString(self.titleBuffer, value->string, self.titleOverflow);
      if (value->string.final && !self.titleOverflow && safeText(self.titleBuffer))
        self.title = self.titleBuffer;
      break;
    default: break;
  }
  self.dirtyAll();
  return 1;
}

size_t TerminalSession::Line::bytes() const {
  return glyphs.size() * sizeof(VTermScreenCell) + links.size() * sizeof(links.front());
}

int TerminalSession::pushLine(int count, const VTermScreenCell *cells, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  const int row = std::min(self.historyPushRow++, self.rows() - 1);
  ++self.screenTop;
  if (self.historyLimit == 0 || self.alternate) return 1;
  auto &line = self.history.emplace_back();
  line.glyphs.assign(cells, cells + count);
  line.continuation = vterm_state_get_lineinfo(self.state, row)->continuation;
  if (!self.links[0].empty() && count == self.columns()) {
    const auto first = self.links[0].begin() + row * count;
    if (std::any_of(first, first + count, [](const auto &link) { return bool(link); }))
      line.links.assign(first, first + count);
  }
  self.historyBytes += line.bytes();
  self.trimHistory();
  return 1;
}

int TerminalSession::popLine(int count, VTermScreenCell *cells, void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  if (self.history.empty()) return 0;
  auto &line = self.history.back();
  const auto copied = std::min(count, static_cast<int>(line.glyphs.size()));
  std::copy_n(line.glyphs.begin(), copied, cells);
  for (int i = copied; i < count; ++i) {
    cells[i] = {};
    cells[i].width = 1;
    cells[i].fg.type = VTERM_COLOR_DEFAULT_FG;
    cells[i].bg.type = VTERM_COLOR_DEFAULT_BG;
  }
  if (count > 0) cells[count - 1].width = 1;
  self.historyBytes -= line.bytes();
  self.history.pop_back();
  --self.screenTop;
  return 1;
}

int TerminalSession::clearHistory(void *data) {
  auto &self = *static_cast<TerminalSession *>(data);
  self.history.clear();
  self.historyBytes = 0;
  self.dirtyAll();
  return 1;
}

void TerminalSession::trimHistory() {
  while (history.size() > static_cast<size_t>(historyLimit) || historyBytes > historyBudget) {
    historyBytes -= history.front().bytes();
    history.pop_front();
  }
}

void TerminalSession::updateString(std::string &text, VTermStringFragment fragment, bool &overflow) {
  if (fragment.initial) {
    text.clear();
    overflow = false;
  }
  if (fragment.len > stringLimit - text.size()) overflow = true;
  if (!overflow && fragment.len) text.append(fragment.str, fragment.len);
}

int TerminalSession::osc(int command, VTermStringFragment fragment, void *data) {
  if (command != 7 && command != 8) return 0;
  auto &self = *static_cast<TerminalSession *>(data);
  self.updateString(self.oscBuffer, fragment, self.oscOverflow);
  if (!fragment.final) return 1;
  const std::string_view payload(self.oscBuffer);
  const bool valid = !self.oscOverflow && safeText(payload);
  if (command == 7) {
    if (valid && payload.substr(0, 7) == "file://") {
      if (auto cwd = location(payload); !cwd.empty()) self.cwd = std::move(cwd);
    }
  } else {
    self.activeLink.reset();
    const auto separator = payload.find(';');
    if (valid && separator != payload.npos) {
      const auto uri = payload.substr(separator + 1);
      const auto cost = uri.size() + sizeof(std::string) + 32;
      if ((uri.substr(0, 8) == "https://" || uri.substr(0, 7) == "http://") &&
          cost <= linkBudget - *self.linkBytes) {
        *self.linkBytes += cost;
        self.activeLink = std::shared_ptr<const std::string>(
            new std::string(uri), [budget = self.linkBytes, cost](const std::string *link) {
              *budget -= cost;
              delete link;
            });
      }
    }
  }
  return 1;
}

const TerminalSession::Line *TerminalSession::historyLine(LineNumber line) const {
  if (line < firstLine() || line >= screenLine()) return nullptr;
  return &history[static_cast<size_t>(line - firstLine())];
}

int TerminalSession::lineWidth(LineNumber line) const {
  const auto *old = historyLine(line);
  return old ? static_cast<int>(old->glyphs.size()) : columns();
}

Cell TerminalSession::cell(Position pos) const {
  Cell result;
  result.glyph.width = 1;
  result.glyph.fg.type = VTERM_COLOR_DEFAULT_FG;
  result.glyph.bg.type = VTERM_COLOR_DEFAULT_BG;
  if (pos.column < 0 || pos.line < firstLine()) return result;
  if (const auto *line = historyLine(pos.line)) {
    if (pos.column < static_cast<int>(line->glyphs.size())) {
      result.glyph = line->glyphs[pos.column];
      if (!line->links.empty()) result.link = line->links[pos.column];
    }
  } else if (pos.column < columns() && pos.line < screenLine() + rows()) {
    const int row = static_cast<int>(pos.line - screenLine());
    vterm_screen_get_cell(screen, {row, pos.column}, &result.glyph);
    if (!links[alternate].empty()) result.link = links[alternate][row * columns() + pos.column];
  }
  return result;
}

bool TerminalSession::wraps(LineNumber line) const {
  if (const auto *old = historyLine(line)) return old->continuation;
  if (line < screenLine() || line >= screenLine() + rows()) return false;
  return vterm_state_get_lineinfo(state, static_cast<int>(line - screenLine()))->continuation;
}

VTermColor TerminalSession::rgb(VTermColor value) const {
  vterm_screen_convert_color_to_rgb(screen, &value);
  return value;
}

VTermPos TerminalSession::cursor() const {
  VTermPos pos{};
  vterm_state_get_cursorpos(state, &pos);
  return pos;
}

} // namespace terminal
