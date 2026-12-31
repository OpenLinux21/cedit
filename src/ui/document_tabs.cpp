#include "document_tabs.hpp"
#include "icons.hpp"
#include "layout_damage.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Rect.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cstdlib>

DocumentTabs::DocumentTabs(int x, int y, int w, int h, int height)
    : Fl_Tabs(x, y, w, h), stripHeight(height) {}

void DocumentTabs::resize(int x, int y, int w, int h) {
  if (Fl_Rect(this) == Fl_Rect(x, y, w, h)) return;
  // These pages fill a fixed-height tab strip's client area. The generic
  // Fl_Tabs resize would first scale the pages and then require resizing them again.
  Fl_Widget::resize(x, y, w, h);
  for (int i = 0; i < children(); ++i) layoutPage(*child(i));
}

void DocumentTabs::layoutPage(Fl_Widget &page) const {
  const Fl_Rect bounds(x(), y() + stripHeight, w(), std::max(1, h() - stripHeight));
  if (Fl_Rect(page) != bounds) page.resize(bounds.x(), bounds.y(), bounds.w(), bounds.h());
}

void DocumentTabs::draw() {
  tracePaint("tabs", *this, Fl_Rect(this));
  Fl_Tabs::draw();
}

int DocumentTabs::closeWidth() const { return 20; }

void DocumentTabs::modified(Fl_Widget *page, bool value) {
  if (value) dirty.insert(page);
  else dirty.erase(page);
}

void DocumentTabs::on_remove(int index) {
  auto *page = child(index);
  dirty.erase(page);
  if (pressed == page) pressed = nullptr;
  if (hovered == page) hovered = nullptr;
  Fl_Tabs::on_remove(index);
}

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
  const auto surface = selected ? selection_color() : page == hovered ?
      fl_color_average(selection_color(), page->color(), 0.4f) : page->color();
  const auto frame = page == push() && !selected ? fl_down(box()) : box();
  draw_box(frame, left, top, width, labelHeight + 10, surface);
  page->draw_label(left + 3, top, width - closeWidth() - 3, labelHeight, tab_align());

  const int center = left + width - closeWidth() / 2;
  const int middle = top + labelHeight / 2;
  const auto ink = fl_contrast(FL_FOREGROUND_COLOR, surface);
  if (dirty.contains(page) && !(hovered == page && overClose)) {
    fl_color(ink);
    fl_pie(center - 3, middle - 3, 6, 6, 0, 360);
  } else if (auto *close = icon(Icon::Close, 12)) {
    close->draw(center - 6, middle - 6);
  }
  if (selected && Fl::focus() == this)
    draw_focus(frame, left, top, width, labelHeight, surface);
}

int DocumentTabs::handle(int event) {
  const int X = Fl::event_x(), Y = Fl::event_y();
  const auto tab = [&] {
    return hit_tabs_area(X, Y) && !hit_overflow_menu(X, Y) ? which(X, Y) : nullptr;
  };
  if (event == FL_MOVE || event == FL_ENTER || event == FL_LEAVE) {
    auto *page = event == FL_LEAVE ? nullptr : tab();
    const bool close = page && hit_close(page, X, Y);
    if (hovered != page || overClose != close) {
      hovered = page;
      overClose = close;
      redraw_tabs();
    }
  }
  if (event == FL_PUSH) {
    pressed = tab();
    dragging = false;
    if (pressed && onContext && Fl::event_button() == FL_RIGHT_MOUSE) {
      auto *page = pressed;
      pressed = nullptr;
      onContext(page);
      return 1;
    }
    if (pressed && Fl::event_button() == FL_MIDDLE_MOUSE) return 1;
    if (pressed && hit_close(pressed, X, Y)) pressed = nullptr;
    pressX = X;
  }
  if (event == FL_DRAG && pressed && onReorder && Fl::event_state(FL_BUTTON1) &&
      (dragging || std::abs(X - pressX) >= 6)) {
    dragging = true;
    if (auto *over = tab(); over && pressed != over) {
      const int from = find(pressed), to = find(over);
      const int middle = x() + tab_offset + tab_pos[to] + tab_width[to] / 2;
      if ((to < from && X < middle) || (to > from && X >= middle)) onReorder(from, to);
    }
    redraw_tabs();
    return 1;
  }
  if (event == FL_RELEASE) {
    auto *page = pressed;
    pressed = nullptr;
    if (page && Fl::event_button() == FL_MIDDLE_MOUSE) {
      if (page == tab()) page->do_callback(FL_REASON_CLOSED);
      return 1;
    }
    if (dragging) {
      dragging = false;
      push(nullptr);
      if (page && value(page)) do_callback(FL_REASON_SELECTED);
      return 1;
    }
  }
  if (event == FL_KEYBOARD && Fl::event_key() == FL_Menu && onContext && value()) {
    onContext(value());
    return 1;
  }
  return Fl_Tabs::handle(event);
}

int DocumentTabs::hit_close(Fl_Widget *page, int eventX, int eventY) {
  const int index = find(page);
  if (index < 0 || index >= tab_count || tab_flags[index] || !hit_tabs_area(eventX, eventY) ||
      hit_overflow_menu(eventX, eventY))
    return 0;
  const int right = x() + tab_offset + tab_pos[index] + tab_width[index];
  return eventX >= right - closeWidth() && eventX < right;
}
