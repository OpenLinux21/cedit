#pragma once

#include <FL/Fl_Tabs.H>
#include <functional>
#include <set>

class DocumentTabs : public Fl_Tabs {
public:
  DocumentTabs(int x, int y, int w, int h, int stripHeight);
  void resize(int x, int y, int w, int h) override;
  void layoutPage(Fl_Widget &page) const;
  std::function<void(int, int)> onReorder;
  std::function<void(Fl_Widget *)> onContext;
  void modified(Fl_Widget *page, bool value);
  int handle(int event) override;

protected:
  void draw() override;
  void draw_tab(int left, int next, int width, int height, Fl_Widget *page,
                int flags, int side) override;
  int hit_close(Fl_Widget *page, int x, int y) override;
  void on_remove(int index) override;

private:
  int stripHeight;
  int closeWidth() const;
  std::set<Fl_Widget *> dirty;
  Fl_Widget *hovered = nullptr, *pressed = nullptr;
  int pressX = 0;
  bool overClose = false, dragging = false;
};
