#pragma once

#include <FL/Fl_Group.H>
#include <FL/Fl_Rect.H>
#include <FL/fl_draw.H>
#include <cstdio>
#include <cstdlib>

inline bool paintTraceEnabled() {
  static const bool enabled = [] {
    const auto *value = std::getenv("CEDIT_TRACE_PAINT");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  return enabled;
}

inline void tracePaint(const char *name, const Fl_Widget &widget, const Fl_Rect &bounds) {
  if (!paintTraceEnabled()) return;
  int x, y, w, h;
  fl_clip_box(bounds.x(), bounds.y(), bounds.w(), bounds.h(), x, y, w, h);
  std::fprintf(stderr, "cedit paint %s damage=%x bounds=%d,%d,%d,%d clip=%d,%d,%d,%d\n",
               name, static_cast<unsigned>(widget.damage()),
               bounds.x(), bounds.y(), bounds.w(), bounds.h(), x, y, w, h);
}

inline void damageLayout(Fl_Widget *background, const Fl_Rect &before, const Fl_Rect &after) {
  // A transparent group cannot erase vacated pixels. Repaint from the nearest
  // background owner so FLTK also redraws intersecting siblings in order.
  while (background && !background->box() && !background->as_window())
    background = background->parent();
  if (!background) return;

  const bool vacated = before.w() > 0 && before.h() > 0 &&
      (before.x() < after.x() || before.y() < after.y() ||
       before.r() > after.r() || before.b() > after.b());
  if (paintTraceEnabled())
    std::fprintf(stderr, "cedit layout old=%d,%d,%d,%d new=%d,%d,%d,%d damage-old=%d\n",
                 before.x(), before.y(), before.w(), before.h(),
                 after.x(), after.y(), after.w(), after.h(), vacated);
  if (vacated)
    background->damage(FL_DAMAGE_ALL, before.x(), before.y(), before.w(), before.h());
  background->damage(FL_DAMAGE_ALL, after.x(), after.y(), after.w(), after.h());
}
