#include "terminal_widget.hpp"

#include "i18n.hpp"
#include "terminal_input.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Menu_Button.H>
#include <FL/filename.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cmath>
#include <limits>

namespace terminal {
namespace {

std::uint32_t rgbValue(Fl_Color color) {
  uchar r, g, b;
  Fl::get_color(color, r, g, b);
  return (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | b;
}

Fl_Color flColor(std::uint32_t rgb) {
  return fl_rgb_color((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

bool wordCell(const VTermScreenCell &cell) {
  const auto ch = cell.chars[0];
  return ch >= 128 || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
         (ch >= '0' && ch <= '9') || ch == '_';
}

} // namespace

TerminalWidget::Surface::Surface(TerminalWidget &widget) : Fl_Widget(0, 0, 1, 1), owner(widget) {}
void TerminalWidget::Surface::draw() { owner.drawSurface(); }
int TerminalWidget::Surface::handle(int event) { return owner.handleSurface(event); }

TerminalWidget::TerminalWidget(TerminalSession &model, std::function<bool()> key)
    : Fl_Group(0, 0, 1, 1), session(model), shortcut(std::move(key)) {
  scrollbar.callback([](Fl_Widget *, void *data) {
    auto &self = *static_cast<TerminalWidget *>(data);
    self.top = self.session.firstLine() + self.scrollbar.value();
    self.following = self.top >= self.session.screenLine();
    self.surface.redraw();
    self.updateCursor();
  }, this);
  scrollbar.linesize(3);
  end();
}

TerminalWidget::~TerminalWidget() {
  closing = true;
  hide();
  Fl::remove_timeout(refresh, this);
  Fl::remove_timeout(blink, this);
  Fl::remove_timeout(autoscroll, this);
}

void TerminalWidget::configure(const TerminalSettings &newSettings, std::string_view locale,
                               Fl_Color ideFg, Fl_Color ideBg) {
  settings = newSettings;
  faces = resolveFont(settings.font.empty() ? "monospace" : settings.font, FontRole::Code, locale).faces;
  auto fg = rgbValue(ideFg), bg = rgbValue(ideBg);
  if (settings.theme == TerminalSettings::Dark) { fg = 0xd6deeb; bg = 0x171b22; }
  if (settings.theme == TerminalSettings::Light) { fg = 0x222832; bg = 0xf7f8fa; }
  fg = settings.foreground.value_or(fg);
  bg = settings.background.value_or(bg);
  foreground = flColor(fg);
  background = flColor(bg);
  cursorColor = flColor(settings.cursorColor.value_or(fg));
  selectionColor = settings.selection ? flColor(*settings.selection) :
                   fl_color_average(foreground, background, 0.30f);
  session.configure(settings, fg, bg);
  zoom(0);
}

void TerminalWidget::zoom(int step) {
  if (step) zoomOffset = std::clamp(settings.fontSize + zoomOffset + step, 8, 48) - settings.fontSize;
  fontSize = std::clamp(settings.fontSize + zoomOffset, 8, 48);
  fl_font(faces[0], fontSize);
  width = std::max(1, static_cast<int>(std::ceil(fl_width("M"))) + settings.characterSpacing);
  height = std::max(1, fl_height() + settings.lineSpacing);
  baseline = height - fl_descent() - settings.lineSpacing / 2;
  resize(x(), y(), w(), h());
}

void TerminalWidget::resize(int x, int y, int w, int h) {
  Fl_Widget::resize(x, y, w, h);
  const auto scrollWidth = settings.scrollbar == TerminalSettings::Hidden ? 0 :
                           settings.scrollbar == TerminalSettings::Thin ? 8 : Fl::scrollbar_size();
  const auto pad = settings.padding;
  surface.resize(x, y, std::max(1, w - scrollWidth), h);
  scrollbar.resize(x + w - scrollWidth, y, scrollWidth, h);
  if (scrollWidth) scrollbar.show();
  else scrollbar.hide();
  if (w >= 2 * pad + width && h >= 2 * pad + height) {
    const auto rows = std::clamp((h - 2 * pad) / height, 2, 400);
    const auto columns = std::clamp((surface.w() - 2 * pad) / width, 2, 600);
    if (rows != session.rows() || columns != session.columns()) {
      anchor.reset();
      extent.reset();
    }
    session.resize({rows, columns, columns * width, rows * height});
  }
  forceRedraw = true;
  if (surface.visible_r()) {
    // Geometry already invalidates the containing pane. Queue the new grid and
    // scrollbar damage in the same event instead of painting again on a timer.
    Fl::remove_timeout(refresh, this);
    refresh(this);
  }
}

void TerminalWidget::resetView() {
  following = true;
  anchor.reset();
  extent.reset();
  dragging = mouseReporting = false;
  forceRedraw = true;
  update();
}

bool TerminalWidget::hasFocus() const { return Fl::focus() == &surface; }
void TerminalWidget::focusTerminal() { surface.take_focus(); }

LineNumber TerminalWidget::topLine() const {
  return following ? session.screenLine() : std::clamp(top, session.firstLine(), session.screenLine());
}

void TerminalWidget::update() {
  if (!closing && surface.visible_r() && !Fl::has_timeout(refresh, this))
    Fl::add_timeout(1.0 / 60, refresh, this);
}

void TerminalWidget::refresh(void *data) {
  auto &self = *static_cast<TerminalWidget *>(data);
  if (self.closing || !self.surface.visible_r()) return;
  if (self.lastAlternate != self.session.alternate) self.resetView();
  const auto first = self.session.firstLine(), top = self.topLine();
  const auto screenLine = self.session.screenLine();
  auto area = self.session.takeDamage();
  if (self.forceRedraw || top != self.lastTop || self.lastAlternate != self.session.alternate ||
      first != self.lastHistoryStart || screenLine != self.lastScreenLine) {
    self.syncScrollbar();
    self.surface.redraw();
  } else {
    const int firstRow = std::max(0, static_cast<int>(screenLine - top) + area.start_row);
    const int lastRow = std::min(self.session.rows(), static_cast<int>(screenLine - top) + area.end_row);
    if (lastRow > firstRow)
      self.surface.damage(FL_DAMAGE_USER1, self.surface.x(),
                          self.surface.y() + self.settings.padding + firstRow * self.height,
                          self.surface.w(), (lastRow - firstRow) * self.height);
  }
  self.lastAlternate = self.session.alternate;
  self.lastTop = top;
  self.lastHistoryStart = first;
  self.lastScreenLine = screenLine;
  self.forceRedraw = false;
  if (self.session.cursorBlink && self.hasFocus() && self.following && self.session.running) {
    if (!Fl::has_timeout(blink, &self)) Fl::add_timeout(0.55, blink, &self);
  } else if (Fl::has_timeout(blink, &self)) {
    Fl::remove_timeout(blink, &self);
    self.updateCursor();
  }
}

void TerminalWidget::updateCursor() {
  cursorPhase = true;
  surface.redraw();
  update();
}

void TerminalWidget::blink(void *data) {
  auto &self = *static_cast<TerminalWidget *>(data);
  if (!self.surface.visible_r() || !self.hasFocus() || !self.following || !self.session.running) return;
  self.cursorPhase = !self.cursorPhase;
  const auto cursor = self.session.cursor();
  self.surface.damage(FL_DAMAGE_USER1, self.surface.x(),
                      self.surface.y() + self.settings.padding + cursor.row * self.height,
                      self.surface.w(), self.height);
  Fl::repeat_timeout(0.55, blink, data);
}

void TerminalWidget::syncScrollbar() {
  const auto history = static_cast<int>(session.screenLine() - session.firstLine());
  scrollbar.value(static_cast<int>(topLine() - session.firstLine()), session.rows(), 0, history + session.rows());
}

void TerminalWidget::scroll(int lines) {
  top = std::clamp(topLine() + lines, session.firstLine(), session.screenLine());
  following = top == session.screenLine();
  syncScrollbar();
  updateCursor();
}

Fl_Color TerminalWidget::color(VTermColor value) const {
  if (VTERM_COLOR_IS_DEFAULT_FG(&value)) return foreground;
  if (VTERM_COLOR_IS_DEFAULT_BG(&value)) return background;
  value = session.rgb(value);
  return fl_rgb_color(value.rgb.red, value.rgb.green, value.rgb.blue);
}

void TerminalWidget::drawSurface() {
  fl_push_clip(surface.x(), surface.y(), surface.w(), surface.h());
  fl_rectf(surface.x(), surface.y(), surface.w(), surface.h(), background);
  const int y = surface.y() + settings.padding;
  const auto cursor = session.cursor();
  const auto top = topLine();
  const auto showCursor = following && cursorPhase && session.cursorVisible && session.running;
  for (int row = 0; row < session.rows(); ++row) {
    const int rowY = y + row * height;
    if (fl_not_clipped(surface.x(), rowY, surface.w(), height))
      drawLine(top + row, rowY, cursor, showCursor);
  }
  fl_pop_clip();
}

void TerminalWidget::drawLine(LineNumber line, int y, VTermPos cursor, bool cursorDraw) {
  const int left = surface.x() + settings.padding;
  const auto columns = std::min(session.columns(), session.lineWidth(line));
  for (int col = 0; col < columns;) {
    const auto cell = session.cell({line, col});
    const auto &glyph = cell.glyph;
    if (glyph.chars[0] == std::numeric_limits<std::uint32_t>::max()) {
      ++col;
      continue;
    }
    auto fg = color(glyph.fg), bg = color(glyph.bg);
    if (glyph.attrs.reverse) std::swap(fg, bg);
    const int span = std::clamp(static_cast<int>(glyph.width), 1, columns - col);
    const int x = left + col * width, w = span * width;
    const auto cursorHere = cursorDraw && line == session.screenLine() + cursor.row &&
                            cursor.col >= col && cursor.col < col + span;
    if (selected({line, col}) || (span > 1 && selected({line, col + 1}))) {
      bg = selectionColor;
      fg = fl_contrast(fg, bg);
    }
    const auto block = cursorHere && session.cursorShape == VTERM_PROP_CURSORSHAPE_BLOCK && hasFocus();
    if (block) {
      bg = cursorColor;
      fg = fl_contrast(background, bg);
    }
    if (bg != background) fl_rectf(x, y, w, height, bg);
    if (glyph.chars[0] && !glyph.attrs.conceal) {
      const auto text = cellText(glyph);
      fl_font(faces[glyph.attrs.bold + 2 * glyph.attrs.italic], fontSize);
      fl_color(fg);
      fl_push_clip(x, y, w, height);
      fl_draw(text.data(), static_cast<int>(text.size()), x, y + baseline);
      fl_pop_clip();
    }
    fl_color(fg);
    if (glyph.attrs.underline || cell.link) fl_xyline(x, y + height - 2, x + w - 1);
    if (glyph.attrs.underline == VTERM_UNDERLINE_DOUBLE) fl_xyline(x, y + height - 4, x + w - 1);
    if (glyph.attrs.strike) fl_xyline(x, y + baseline / 2, x + w - 1);
    if (cursorHere && !block) {
      if (!hasFocus()) fl_rect(x, y, w, height, cursorColor);
      else if (session.cursorShape == VTERM_PROP_CURSORSHAPE_UNDERLINE)
        fl_rectf(x, y + height - 2, w, 2, cursorColor);
      else fl_rectf(x + (cursor.col - col) * width, y, 2, height, cursorColor);
    }
    col += span;
  }
}

Position TerminalWidget::point() const {
  const auto row = std::clamp((Fl::event_y() - surface.y() - settings.padding) / height, 0, session.rows() - 1);
  const auto col = std::clamp((Fl::event_x() - surface.x() - settings.padding) / width, 0, session.columns() - 1);
  return {topLine() + row, col};
}

bool TerminalWidget::selected(Position pos) const {
  return anchor && extent && !(pos < std::min(*anchor, *extent)) && !(std::max(*anchor, *extent) < pos);
}

void TerminalWidget::selectAt(Position pos, int clicks) {
  anchor = pos;
  extent.reset();
  if (!clicks) return;
  const int last = std::min(session.columns(), session.lineWidth(pos.line)) - 1;
  if (clicks > 1) {
    anchor->column = 0;
    extent = Position{pos.line, last};
  } else {
    const bool word = wordCell(session.cell(pos).glyph);
    extent = pos;
    while (anchor->column > 0 && wordCell(session.cell({pos.line, anchor->column - 1}).glyph) == word)
      --anchor->column;
    while (extent->column < last && wordCell(session.cell({pos.line, extent->column + 1}).glyph) == word)
      ++extent->column;
  }
}

void TerminalWidget::extendSelection(Position pos) {
  if (!anchor) return;
  extent = pos;
  surface.redraw();
}

std::string TerminalWidget::lineText(LineNumber line, int start, int end, std::vector<int> *columns) const {
  std::string text;
  for (int col = start; col <= end; ++col) {
    const auto cell = session.cell({line, col});
    const auto glyph = cellText(cell.glyph);
    if (columns) columns->insert(columns->end(), glyph.size(), col);
    text += glyph;
  }
  return text;
}

std::string TerminalWidget::selectionText() const {
  if (!anchor || !extent) return {};
  const auto from = std::min(*anchor, *extent), to = std::max(*anchor, *extent);
  std::string text;
  for (auto line = std::max(from.line, session.firstLine()); line <= to.line; ++line) {
    const auto first = line == from.line ? from.column : 0;
    if (line > from.line && !session.wraps(line)) text += '\n';
    const auto last = line == to.line ? to.column : session.lineWidth(line) - 1;
    auto part = lineText(line, first, last);
    if (!session.wraps(line + 1)) {
      const auto keep = part.find_last_not_of(' ');
      if (keep == part.npos) part.clear();
      else part.resize(keep + 1);
    }
    if (text.size() + part.size() > 1024 * 1024) break;
    text += part;
  }
  return text;
}

void TerminalWidget::setPrimary() {
  const auto text = selectionText();
  if (!text.empty()) Fl::copy(text.data(), static_cast<int>(text.size()), 0);
}

void TerminalWidget::copy() {
  const auto text = selectionText();
  if (!text.empty()) Fl::copy(text.data(), static_cast<int>(text.size()), 1);
}

void TerminalWidget::paste() { Fl::paste(surface, 1); }

void TerminalWidget::search() {
  fl_message_title(tr("Search Terminal History"));
  const char *entry = fl_input("%s", query.c_str(), tr("Find earlier output (case sensitive):"));
  if (!entry || !*entry) return;
  const auto firstLine = session.firstLine(), lastLine = session.screenLine() + session.rows() - 1;
  const bool repeat = query == entry && anchor && extent;
  query = entry;
  auto line = repeat ? std::clamp(anchor->line, firstLine, lastLine) : lastLine;
  const int stopColumn = repeat ? anchor->column : session.lineWidth(line);
  for (auto visited = firstLine; visited <= lastLine; ++visited) {
    std::vector<int> columns;
    const int last = visited == firstLine ? stopColumn - 1 : session.lineWidth(line) - 1;
    const auto text = lineText(line, 0, last, &columns);
    const auto offset = text.rfind(query);
    if (offset != std::string::npos) {
      anchor = Position{line, columns[offset]};
      extent = Position{line, columns[offset + query.size() - 1]};
      top = std::clamp(line, firstLine, session.screenLine());
      following = top == session.screenLine();
      syncScrollbar();
      surface.redraw();
      return;
    }
    line = line == firstLine ? lastLine : line - 1;
  }
  fl_message("%s", tr("No earlier match in terminal history."));
}

void TerminalWidget::contextMenu(Position pos) {
  const auto link = session.cell(pos).link;
  auto *parent = Fl_Group::current();
  Fl_Group::current(nullptr);
  Fl_Menu_Button menu(Fl::event_x(), Fl::event_y(), 0, 0);
  Fl_Group::current(parent);
  menu.type(Fl_Menu_Button::POPUP3);
  menu.add(tr("Copy"), 0, nullptr, nullptr, extent ? 0 : FL_MENU_INACTIVE);
  menu.add(tr("Paste"), 0, nullptr, nullptr, session.running ? 0 : FL_MENU_INACTIVE);
  menu.add(tr("Search Terminal History"), 0, nullptr);
  menu.add(tr("Clear Terminal"), 0, nullptr);
  menu.add(tr("Open Link"), 0, nullptr, nullptr, link ? 0 : FL_MENU_INACTIVE);
  if (!menu.popup()) return;
  switch (menu.value()) {
    case 0: copy(); break;
    case 1: paste(); break;
    case 2: search(); break;
    case 3: session.clear(); resetView(); break;
    case 4: if (link) fl_open_uri(link->c_str()); break;
    default: break;
  }
}

void TerminalWidget::autoscroll(void *data) {
  auto &self = *static_cast<TerminalWidget *>(data);
  if (!self.dragging || !self.surface.visible_r() || !self.autoDirection) return;
  self.scroll(2 * self.autoDirection);
  self.extendSelection({self.topLine() + (self.autoDirection < 0 ? 0 : self.session.rows() - 1),
                        self.autoColumn});
  Fl::repeat_timeout(0.05, autoscroll, data);
}

int TerminalWidget::handlePointer(int event) {
  const auto pos = point();
  const auto row = static_cast<int>(pos.line - session.screenLine());
  const auto report = session.running && !Fl::event_shift() && following &&
                      session.mouseMode != VTERM_PROP_MOUSE_NONE;
  if (event == FL_MOUSEWHEEL) {
    const auto dy = Fl::event_dy();
    if (!dy) return 1;
    if (Fl::event_ctrl()) zoom(dy < 0 ? 1 : -1);
    else if (report) {
      for (int i = 0; i < std::min(8, std::abs(dy)); ++i)
        session.mouse(row, pos.column, dy < 0 ? 4 : 5, true, input::modifiers());
    } else scroll(3 * dy);
    return 1;
  }
  if (event == FL_PUSH) {
    focusTerminal();
    mouseReporting = report;
    if (mouseReporting) session.mouse(row, pos.column, Fl::event_button(), true, input::modifiers());
    else if (Fl::event_button() == FL_MIDDLE_MOUSE) Fl::paste(surface, 0);
    else if (Fl::event_button() == FL_RIGHT_MOUSE) contextMenu(pos);
    else if (Fl::event_button() == FL_LEFT_MOUSE) {
      if (Fl::event_ctrl()) {
        const auto link = session.cell(pos).link;
        if (link) { fl_open_uri(link->c_str()); return 1; }
      }
      dragging = true;
      selectAt(pos, Fl::event_clicks());
      surface.redraw();
    }
    return 1;
  }
  if (mouseReporting || (report && event == FL_MOVE)) {
    session.mouse(row, pos.column, event == FL_RELEASE ? Fl::event_button() : 0, false, input::modifiers());
    if (event == FL_RELEASE) mouseReporting = false;
  } else if (dragging && event == FL_DRAG) {
    extendSelection(pos);
    autoDirection = Fl::event_y() < surface.y() ? -1 :
                    Fl::event_y() >= surface.y() + surface.h() ? 1 : 0;
    autoColumn = pos.column;
    if (autoDirection && !Fl::has_timeout(autoscroll, this)) Fl::add_timeout(0.05, autoscroll, this);
  } else if (dragging && event == FL_RELEASE) {
    dragging = false;
    Fl::remove_timeout(autoscroll, this);
    setPrimary();
  }
  return 1;
}

int TerminalWidget::handleSurface(int event) {
  switch (event) {
    case FL_SHOW: forceRedraw = true; update(); return 1;
    case FL_HIDE:
      Fl::remove_timeout(refresh, this);
      Fl::remove_timeout(blink, this);
      Fl::remove_timeout(autoscroll, this);
      dragging = mouseReporting = false;
      return 1;
    case FL_FOCUS: session.focus(true); updateCursor(); return 1;
    case FL_UNFOCUS: session.focus(false); updateCursor(); return 1;
    case FL_ENTER: case FL_LEAVE: return 1;
    case FL_MOUSEWHEEL: case FL_PUSH: case FL_DRAG: case FL_RELEASE: case FL_MOVE:
      return handlePointer(event);
    case FL_PASTE:
      if (Fl::event_length() > 0 &&
          !session.paste({Fl::event_text(), static_cast<size_t>(Fl::event_length())}))
        fl_beep(FL_BEEP_ERROR);
      return 1;
    case FL_KEYBOARD:
      if (shortcut && shortcut()) return 1;
      if (Fl::event_shift() && !Fl::event_ctrl() && !Fl::event_alt()) {
        if (Fl::event_key() == FL_Page_Up) { scroll(-session.rows()); return 1; }
        if (Fl::event_key() == FL_Page_Down) { scroll(session.rows()); return 1; }
      }
      if (session.running) {
        if (!following) scroll(static_cast<int>(session.screenLine() - topLine()));
        input::keyboard(session);
      }
      return 1; // keep shell keys (including Ctrl+Q) away from editor/menu shortcuts
    default: return 0;
  }
}

} // namespace terminal
