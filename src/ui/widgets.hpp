#pragma once
#include "document.hpp"
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Multi_Label.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Editor.H>
#include <FL/Fl_Tree.H>
#include <FL/Fl_Tooltip.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <FL/fl_utf8.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Ctrl/Alt/function keys go to the application first so the editor does not swallow them
bool appKey();
void statusChanged();
std::vector<int> editorBreakpoints(const Editor *ed);

class Editor : public Fl_Text_Editor {
public:
  Editor(int X, int Y, int W, int H, Doc &source) : Fl_Text_Editor(X, Y, W, H), doc(source) {
    add_key_binding(FL_Enter, FL_TEXT_EDITOR_ANY_STATE, newline);
    add_key_binding(FL_KP_Enter, FL_TEXT_EDITOR_ANY_STATE, newline);
  }
  ~Editor() override;
  int handle(int event) override;
  void draw() override;
  int sourceCursor() const;
  bool sourceSelection(int &first, int &last) const;
  void selectSource(int first, int last);
  void unfoldForEdit();
  void toggleFold(int sourcePosition);
  bool canFold(int sourcePosition) const;
  void refreshProjection();
  void applyColors(const Style_Table_Entry *table, int count);
  void recalc() {
    display_needs_recalc();
    redraw();
  }
  // Enter: keep the current indentation, indent one more level after '{'
  static int newline(int, Fl_Text_Editor *ed) {
    Fl_Text_Buffer *b = ed->buffer();
    int a = 0, z = 0;
    if (b->selection_position(&a, &z)) {
      b->remove_selection();
      ed->insert_position(a);
    }
    int pos = ed->insert_position();
    int start = b->line_start(pos);
    char *before = b->text_range(start, pos);
    std::string line = before;
    free(before);
    size_t n = 0;
    while (n < line.size() && (line[n] == ' ' || line[n] == '\t')) ++n;
    std::string indent = line.substr(0, n);
    size_t last = line.find_last_not_of(" \t");
    if (last != std::string::npos && line[last] == '{')
      indent += (!indent.empty() && indent[0] == ' ') ? "    " : "\t";
    ed->insert(("\n" + indent).c_str());
    ed->show_insert_position();
    ed->set_changed();
    return 1;
  }

private:
  struct Hidden { int first, last, removedBefore; };
  Doc &doc;
  std::unique_ptr<Fl_Text_Buffer> projection, projectionStyles;
  std::set<int> collapsed;
  std::vector<Hidden> hidden;
  const Style_Table_Entry *styleTable = nullptr;
  int styleCount = 0;
  int decoratedCursor = -1;
  std::string hoverMessage;

  int fromView(int pos) const;
  int toView(int pos) const;
  bool isHidden(int pos) const;
  const FoldRegion *foldAt(int pos) const;
  void rebuildProjection();
  std::string projectText(Fl_Text_Buffer &source) const;
  void updateHover();
  void drawDecorations();
};

// Draggable splitter
class Splitter : public Fl_Box {
public:
  bool vertical; // true: vertical bar, dragged left/right
  std::function<void(int)> onDrag;
  Splitter(bool v) : Fl_Box(0, 0, 1, 1), vertical(v) { box(FL_FLAT_BOX); }
  int handle(int e) override {
    switch (e) {
      case FL_ENTER:
        if (active()) window()->cursor(vertical ? FL_CURSOR_WE : FL_CURSOR_NS);
        return 1;
      case FL_LEAVE: window()->cursor(FL_CURSOR_DEFAULT); return 1;
      case FL_PUSH: return 1;
      case FL_DRAG:
        if (onDrag) onDrag(vertical ? Fl::event_x() : Fl::event_y());
        return 1;
      case FL_RELEASE: return 1;
    }
    return Fl_Box::handle(e);
  }
};

class Problems : public Fl_Hold_Browser {
public:
  using Fl_Hold_Browser::Fl_Hold_Browser;
  int handle(int event) override {
    if (event == FL_KEYBOARD && appKey()) return 1;
    if (event == FL_KEYBOARD && (Fl::event_key() == FL_Enter || Fl::event_key() == FL_KP_Enter)) {
      do_callback();
      return 1;
    }
    const int handled = Fl_Hold_Browser::handle(event);
    if (event == FL_RELEASE && Fl::event_button() == FL_LEFT_MOUSE &&
        Fl::event_is_click() && Fl::event_clicks() && value() > 0) {
      int X, Y, W, H;
      bbox(X, Y, W, H);
      if (Fl::event_inside(X, Y, W, H))
        if (auto *row = find_item(Fl::event_y()); row && lineno(row) == value()) do_callback();
    }
    return handled;
  }
};

class DiagnosticBrowser : public Problems {
public:
  using Problems::Problems;
  std::function<void(int, bool)> onContext;
  int handle(int event) override;

private:
  int pointerRow();
};

static const int PAD = 6, MENU_H = 28, TOOLBAR_H = 30, STATUS_H = 26, TAB_H = 28, HEADER_H = 26;

enum class BottomPane { None, Problems, Build, Terminal };

class Body : public Fl_Group {
public:
  Fl_Tree *tree = nullptr;
  Fl_Box *treeTitle = nullptr;
  Fl_Button *treeNew = nullptr;
  Splitter *vsplit = nullptr, *hsplit = nullptr;
  Fl_Tabs *tabs = nullptr;
  Fl_Widget *breadcrumb = nullptr;
  Fl_Box *welcome = nullptr;
  Fl_Button *header = nullptr;
  Fl_Button *problemsButton = nullptr, *buildButton = nullptr, *terminalButton = nullptr;
  Fl_Hold_Browser *problems = nullptr;
  Fl_Widget *terminalPane = nullptr, *buildPane = nullptr;
  int treeW = 240, panelH = 160, terminalH = 280, buildH = 220;
  bool collapsed = false;
  bool terminalCollapsed = false, terminalMaximized = false;
  BottomPane bottom = BottomPane::Problems;

  Body(int X, int Y, int W, int H) : Fl_Group(X, Y, W, H) {
    // FLTK also uses the parent's box to erase the tab strip on a partial redraw.
    box(FL_FLAT_BOX);
    clip_children(1);
  }
  void resize(int X, int Y, int W, int H) override {
    if (x() == X && y() == Y && w() == W && h() == H) return;
    if (visible_r() && parent() &&
        (X > x() || Y > y() || X + W < x() + w() || Y + H < y() + h()))
      parent()->damage(FL_DAMAGE_ALL, x(), y(), w(), h());
    Fl_Widget::resize(X, Y, W, H);
    layout();
    redraw();
  }
  void layout() {
    const auto place = [this](Fl_Widget *widget, int X, int Y, int W, int H) {
      if (widget->x() == X && widget->y() == Y && widget->w() == W && widget->h() == H) return;
      const bool repaint = widget->visible_r();
      // Repaint from the parent so siblings and gaps in the vacated area are restored.
      if (repaint) damage(FL_DAMAGE_ALL, widget->x(), widget->y(), widget->w(), widget->h());
      widget->resize(X, Y, W, H);
      if (repaint) damage(FL_DAMAGE_ALL, X, Y, W, H);
    };
    int inner = w() - 2 * PAD;
    int tw = std::max(120, std::min(treeW, inner - 320));
    const bool term = bottom == BottomPane::Terminal && !terminalCollapsed && terminalPane;
    const bool build = bottom == BottomPane::Build && buildPane;
    const bool diagnostics = bottom == BottomPane::Problems && !collapsed;
    const int available = h();
    int ph = 0;
    if (diagnostics) ph = std::clamp(panelH, 90, std::max(90, available - 180));
    if (build) ph = std::clamp(buildH, 110, std::max(110, available - 100));
    if (term) ph = terminalMaximized ? available : std::clamp(terminalH, 120, std::max(120, available - 100));
    const int top = available - ph - (ph ? PAD : 0);
    const bool showWorkspace = top > HEADER_H;
    const bool hasDocuments = tabs->children() > 0;
    int X = x() + PAD, ex = X + tw + PAD, ew = inner - tw - PAD;
    place(treeTitle, X, y(), tw - HEADER_H, HEADER_H);
    place(treeNew, X + tw - HEADER_H, y(), HEADER_H, HEADER_H);
    for (auto *widget : std::array<Fl_Widget *, 4>{treeTitle, treeNew, tree, vsplit}) {
      if (showWorkspace) widget->show();
      else widget->hide();
    }
    // Both views occupy the same rectangle, so hide the inactive one before showing the other.
    if (!showWorkspace || hasDocuments) welcome->hide();
    if (!showWorkspace || !hasDocuments) tabs->hide();
    if (breadcrumb && (!showWorkspace || !hasDocuments)) breadcrumb->hide();
    if (showWorkspace) {
      place(tree, X, y() + HEADER_H, tw, top - HEADER_H);
      place(vsplit, X + tw, y(), PAD, top);
      const int breadcrumbHeight = breadcrumb ? 24 : 0;
      place(tabs, ex, y(), ew, std::max(TAB_H + 1, top - breadcrumbHeight));
      if (breadcrumb) place(breadcrumb, ex, y() + top - breadcrumbHeight, ew, breadcrumbHeight);
      place(welcome, ex, y(), ew, top);
      for (int i = 0; i < tabs->children(); ++i)
        place(tabs->child(i), ex, y() + TAB_H, ew, std::max(1, top - TAB_H - breadcrumbHeight));
      if (hasDocuments) {
        tabs->show();
        if (breadcrumb) breadcrumb->show();
      }
      else welcome->show();
    }
    place(hsplit, X, y() + top, inner, PAD);
    const auto paneY = y() + top + PAD;
    if (ph && !(term && terminalMaximized)) hsplit->show();
    else hsplit->hide();
    place(header, X, paneY, inner, HEADER_H);
    place(problems, X, paneY + HEADER_H, inner, std::max(1, ph - HEADER_H));
    if (diagnostics) { header->show(); problems->show(); }
    else { header->hide(); problems->hide(); }
    for (const auto &[pane, visible] : {std::pair{terminalPane, term}, std::pair{buildPane, build}}) {
      if (!pane) continue;
      if (visible) { place(pane, X, paneY, inner, ph); pane->show(); }
      else pane->hide();
    }
    problemsButton->value(diagnostics);
    buildButton->value(build);
    terminalButton->value(term);
  }
};

// Directory tree that opens files with Enter
class Tree : public Fl_Tree {
public:
  std::function<void(Fl_Tree_Item *)> onEnter;
  std::function<void(Fl_Tree_Item *, bool)> onContext;
  using Fl_Tree::Fl_Tree;
  void setArrowColor(Fl_Color color);
  void hover(Fl_Tree_Item *item);
  int handle(int e) override {
    if (e == FL_ENTER || e == FL_MOVE)
      hover((Fl::event_inside(_vscroll) && _vscroll->visible()) ||
            (Fl::event_inside(_hscroll) && _hscroll->visible()) ? nullptr : find_clicked(1));
    if (e == FL_LEAVE || e == FL_MOUSEWHEEL || e == FL_PUSH) hover(nullptr);
    if (e == FL_PUSH && !(_vscroll->visible() && Fl::event_inside(_vscroll)) &&
        !(_hscroll->visible() && Fl::event_inside(_hscroll))) {
      auto *item = find_clicked(1);
      if (Fl::event_button() == FL_RIGHT_MOUSE) {
        take_focus();
        if (onContext) onContext(item, true);
        return 1;
      }
      if (Fl::event_button() == FL_LEFT_MOUSE && !item) {
        deselect_all(nullptr, 0);
        set_item_focus(nullptr);
        redraw();
      }
    }
    if (e == FL_KEYBOARD && Fl::event_key() == FL_Menu) {
      if (onContext) onContext(first_selected_item(), false);
      return 1;
    }
    if (e == FL_KEYBOARD && appKey()) return 1;
    if (e == FL_KEYBOARD && (Fl::event_key() == FL_Enter || Fl::event_key() == FL_KP_Enter)) {
      if (Fl_Tree_Item *it = get_item_focus()) {
        if (onEnter) onEnter(it);
        return 1;
      }
    }
    return Fl_Tree::handle(e);
  }

private:
  Fl_Tree_Item *hovered = nullptr;
  std::unique_ptr<Fl_RGB_Image> expandArrow, collapseArrow;
};

class MainWindow : public Fl_Double_Window {
public:
  using Fl_Double_Window::Fl_Double_Window;
  int handle(int e) override {
    if (e == FL_SHORTCUT) {
      if (appKey()) return 1;
      if (Fl::event_key() == FL_Escape) return 1; // Esc must not close the main window
    }
    return Fl_Double_Window::handle(e);
  }
};

class MainMenu : public Fl_Menu_Bar {
public:
  using Fl_Menu_Bar::Fl_Menu_Bar;
  ~MainMenu() override { clearIcons(); }
  void addIcons();
  void clearIcons();

private:
  std::map<int, Fl_Multi_Label> labels;
};
