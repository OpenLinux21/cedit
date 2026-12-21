#pragma once

#include <FL/Fl_Tabs.H>

class DocumentTabs : public Fl_Tabs {
public:
  using Fl_Tabs::Fl_Tabs;

protected:
  void draw_tab(int left, int next, int width, int height, Fl_Widget *page,
                int flags, int side) override;
  int hit_close(Fl_Widget *page, int x, int y) override;

private:
  int closeWidth() const;
};
