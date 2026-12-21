#include "document_tabs.hpp"

#include <FL/Fl.H>
#include <FL/fl_draw.H>

int DocumentTabs::closeWidth() const { return labelsize() / 2 + 7; }

void DocumentTabs::draw_tab(int left, int next, int width, int height, Fl_Widget *page,
                           int flags, int side) {
  // Document tabs are above the editor and use FLTK's pulldown overflow.
  if (height <= 0 || flags || !(page->when() & FL_WHEN_CLOSED)) {
    Fl_Tabs::draw_tab(left, next, width, height, page, flags, side);
    return;
  }
  left += tab_offset;
  const bool selected = page->visible();
  const int top = y() + (selected ? 0 : 2);
  const int labelHeight = height + Fl::box_dh(box()) - (top - y());
  const auto surface = selected ? selection_color() : page->selection_color();
  const auto frame = page == push() && !selected ? fl_down(box()) : box();
  draw_box(frame, left, top, width, labelHeight + 10, surface);
  page->draw_label(left, top, width - closeWidth(), labelHeight, tab_align());

  const int size = labelsize() / 2;
  const auto ink = fl_contrast(FL_FOREGROUND_COLOR, surface);
  fl_draw_symbol("@3+", left + width - size - 5, top + (labelHeight - size) / 2,
                 size, size, active_r() ? ink : fl_inactive(ink));
  if (selected && Fl::focus() == this)
    draw_focus(frame, left, top, width, labelHeight, surface);
}

int DocumentTabs::hit_close(Fl_Widget *page, int eventX, int eventY) {
  const int index = find(page);
  if (index < 0 || index >= tab_count || tab_flags[index] || !hit_tabs_area(eventX, eventY) ||
      hit_overflow_menu(eventX, eventY))
    return 0;
  const int right = x() + tab_offset + tab_pos[index] + tab_width[index];
  return eventX >= right - closeWidth() && eventX < right;
}
