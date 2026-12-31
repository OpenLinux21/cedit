#pragma once

#include "document_tabs.hpp"
#include "terminal_manager.hpp"
#include "terminal_widget.hpp"

#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>

namespace terminal {

enum class PanelAction { New, Shell, Rename, Restart, Clear, Collapse, Maximize, Hide };

class TerminalPanel : public Fl_Group {
public:
  TerminalPanel(std::function<void(PanelAction)> action, std::function<void()> empty,
                std::function<bool()> shortcut);
  ~TerminalPanel() override;

  bool empty() const { return pages.empty(); }
  bool hasFocus() const;
  void focusTerminal();
  void resize(int x, int y, int w, int h) override;
  void configure(const TerminalSettings &settings, std::string_view locale, Fl_Color fg, Fl_Color bg,
                 Fl_Color inactiveTab, Fl_Color activeTab);
  std::string addSession(const std::filesystem::path &directory, std::string shell = {});
  std::string restart();
  void closeActive();
  void clearActive();
  void renameActive();
  void cycle(int direction);
  TerminalWidget *activeWidget();

private:
  void draw() override;
  static constexpr int toolbarHeight = 28, tabHeight = 28;

  struct Page {
    TerminalSession *session;
    TerminalWidget *widget;
    std::string label, status;
  };

  static void finishClose(void *panel);
  Page *active();
  void scheduleClose(TerminalWidget *widget);
  void update(Page &page);
  void focusPage();

  TerminalManager manager;
  TerminalSettings settings;
  std::string locale = "en_US";
  Fl_Color fg = FL_BLACK, bg = FL_WHITE, inactiveTab = FL_BACKGROUND_COLOR, activeTab = FL_BACKGROUND2_COLOR;
  std::function<void(PanelAction)> action;
  std::function<void()> onEmpty;
  std::function<bool()> shortcut;
  Fl_Box info{0, 0, 1, 1};
  DocumentTabs tabs{0, 0, 1, 1, tabHeight};
  std::array<Fl_Button *, 8> buttons{};
  std::vector<std::unique_ptr<Page>> pages;
  TerminalWidget *closing = nullptr;
  unsigned nextSession = 1;
};

} // namespace terminal
