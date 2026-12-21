#pragma once

#include "fonts.hpp"
#include "terminal_session.hpp"

#include <FL/Fl_Group.H>
#include <FL/Fl_Scrollbar.H>

namespace terminal {

class TerminalWidget : public Fl_Group {
public:
  TerminalWidget(TerminalSession &session, std::function<bool()> shortcut);
  ~TerminalWidget() override;

  void resize(int x, int y, int w, int h) override;
  void configure(const TerminalSettings &settings, std::string_view locale, Fl_Color ideFg, Fl_Color ideBg);
  void update();
  void resetView();
  void focusTerminal();
  bool hasFocus() const;
  void copy();
  void paste();
  void search();
  void zoom(int step);
  void resetZoom() { zoomOffset = 0; zoom(0); }

private:
  class Surface : public Fl_Widget {
  public:
    explicit Surface(TerminalWidget &owner);
    void draw() override;
    int handle(int event) override;

  private:
    TerminalWidget &owner;
  };

  static void refresh(void *data);
  static void blink(void *data);
  static void autoscroll(void *data);
  void drawSurface();
  void drawLine(LineNumber line, int y, VTermPos cursor, bool cursorDraw);
  int handleSurface(int event);
  int handlePointer(int event);
  void updateCursor();
  void scroll(int lines);
  void syncScrollbar();
  void contextMenu(Position pos);
  void selectAt(Position pos, int clicks);
  void extendSelection(Position pos);
  void setPrimary();
  bool selected(Position pos) const;
  std::string selectionText() const;
  std::string lineText(LineNumber line, int start, int end, std::vector<int> *columns = nullptr) const;
  Position point() const;
  Fl_Color color(VTermColor color) const;
  LineNumber topLine() const;

  TerminalSession &session;
  std::function<bool()> shortcut;
  Surface surface{*this};
  Fl_Scrollbar scrollbar{0, 0, 1, 1};
  TerminalSettings settings;
  std::array<Fl_Font, 4> faces{FL_COURIER, FL_COURIER_BOLD, FL_COURIER_ITALIC, FL_COURIER_BOLD_ITALIC};
  Fl_Color foreground = FL_BLACK, background = FL_WHITE, selectionColor = FL_SELECTION_COLOR;
  Fl_Color cursorColor = FL_BLACK;
  int width = 8, height = 16, baseline = 12, fontSize = 14, zoomOffset = 0;
  LineNumber top = 0, lastTop = 0, lastHistoryStart = 0, lastScreenLine = 0;
  bool following = true, lastAlternate = false, cursorPhase = true, forceRedraw = true;
  bool dragging = false, mouseReporting = false;
  bool closing = false;
  int autoDirection = 0, autoColumn = 0;
  std::optional<Position> anchor, extent;
  std::string query;
};

} // namespace terminal
