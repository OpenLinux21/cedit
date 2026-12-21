#pragma once
#include "widgets.hpp"
#include "i18n.hpp"
#include "fonts.hpp"

// ============================================================ Font dialog
class Preview : public Fl_Widget {
public:
  Fl_Font font = FL_COURIER;
  int size = 14;
  Preview(int X, int Y, int W, int H) : Fl_Widget(X, Y, W, H) {}
  void draw() override {
    fl_draw_box(FL_DOWN_BOX, x(), y(), w(), h(), FL_WHITE);
    fl_push_clip(x() + 3, y() + 3, w() - 6, h() - 6);
    fl_font(font, size);
    fl_color(FL_BLACK);
    static const char *lines[] = {"#include <stdio.h>", "int main(void) {",
                                  "    printf(\"Hello, world %d\\n\", 0x1F);",
                                  "    return 0; // 0O 1lI {}[]", "}"};
    int Y = y() + 6 + size;
    for (const char *l : lines) {
      fl_draw(l, x() + 8, Y);
      Y += fl_height() + 2;
    }
    fl_pop_clip();
  }
};

struct FontDialog {
  struct Entry { Fl_Font id; std::string name; int mono; }; // mono: -1 not tested yet
  static std::vector<Entry> &fonts() {
    static std::vector<Entry> list;
    if (list.empty()) {
      std::set<std::string> seen;
      for (const auto &family : installedFonts())
        if (seen.insert(family.name).second) list.push_back({family.faces[0], family.name, -1});
      std::sort(list.begin(), list.end(), [](const Entry &a, const Entry &b) {
        return lowerAscii(a.name) < lowerAscii(b.name);
      });
    }
    return list;
  }
  static bool isMono(Entry &e) {
    if (e.mono < 0) {
      fl_font(e.id, 16);
      double a = fl_width("i"), b = fl_width("W"), c = fl_width("m"), d = fl_width(" ");
      e.mono = (a > 0 && a == b && b == c && c == d) ? 1 : 0;
    }
    return e.mono == 1;
  }

  Fl_Double_Window win{560, 460, tr("Select Code Font")};
  Fl_Input search{70, 10, 310, 28, tr("Search:")};
  Fl_Check_Button mono{392, 10, 158, 28, tr("Monospace only")};
  Fl_Hold_Browser list{10, 46, 540, 220};
  Fl_Spinner size{60, 274, 80, 28, tr("Size:")};
  Preview preview{10, 310, 540, 104};
  Fl_Return_Button ok{360, 424, 90, 28, tr("OK")};
  Fl_Button cancel{460, 424, 90, 28, tr("Cancel")};
  Fl_Font chosen;
  bool accepted = false;

  FontDialog(Fl_Font current, int currentSize, bool onlyMonospace = false) : chosen(current) {
    win.end();
    if (onlyMonospace) {
      mono.value(1);
      mono.deactivate();
    }
    size.range(8, 48);
    size.step(1);
    size.value(currentSize);
    list.format_char(0);
    preview.font = current;
    preview.size = currentSize;
    search.when(FL_WHEN_CHANGED);
    search.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->fill(); }, this);
    mono.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->fill(); }, this);
    list.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->update(); }, this);
    size.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->update(); }, this);
    ok.callback([](Fl_Widget *, void *p) {
      auto *d = static_cast<FontDialog *>(p);
      d->update();
      d->accepted = true;
      d->win.hide();
    }, this);
    cancel.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->win.hide(); }, this);
    fill();
  }
  void fill() {
    list.clear();
    std::string key = lowerAscii(search.value());
    for (Entry &e : fonts()) {
      if (!key.empty() && lowerAscii(e.name).find(key) == std::string::npos) continue;
      if (mono.value() && !isMono(e)) continue;
      list.add(e.name.c_str(), reinterpret_cast<void *>(static_cast<intptr_t>(e.id)));
      if (e.id == chosen) {
        list.value(list.size());
        list.middleline(list.size());
      }
    }
    list.redraw();
  }
  void update() {
    if (list.value() > 0)
      chosen = static_cast<Fl_Font>(reinterpret_cast<intptr_t>(list.data(list.value())));
    preview.font = chosen;
    preview.size = static_cast<int>(size.value());
    preview.redraw();
  }
  bool run() {
    win.set_modal();
    win.show();
    while (win.shown()) Fl::wait();
    return accepted;
  }
};

