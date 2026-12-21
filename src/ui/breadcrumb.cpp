#include "breadcrumb.hpp"

#include "i18n.hpp"
#include "icons.hpp"
#include "workspace_files.hpp"

#include <FL/Fl_Button.H>
#include <FL/fl_draw.H>
#include <algorithm>

namespace { constexpr int inset = 6; }

void Breadcrumb::path(const fs::path &workspace, const fs::path &document, std::string title) {
  if (root == workspace && file == document && name == title) return;
  root = workspace;
  file = document;
  name = std::move(title);
  clear();
  segments.clear();
  auto *previous = current();
  begin();
  const auto add = [&](const fs::path &at, const std::string &text, bool active) {
    auto *button = new Fl_Button(x(), y(), 1, h());
    button->box(FL_FLAT_BOX);
    button->down_box(FL_THIN_DOWN_BOX);
    button->align(FL_ALIGN_INSIDE | FL_ALIGN_CLIP | FL_ALIGN_LEFT | FL_ALIGN_IMAGE_NEXT_TO_TEXT);
    button->copy_label(escLabel(text).c_str());
    button->copy_tooltip(u8(at).c_str());
    button->color(color());
    button->labelcolor(foreground);
    button->selection_color(selection);
    if (!active) button->clear_visible_focus();
    else button->callback([](Fl_Widget *widget, void *data) {
      auto &self = *static_cast<Breadcrumb *>(data);
      const auto item = std::find_if(self.segments.begin(), self.segments.end(),
                                    [widget](const auto &segment) { return segment.button == widget; });
      if (item != self.segments.end() && self.activateSegment)
        self.activateSegment(item->path, item == std::prev(self.segments.end()));
    }, this);
    segments.push_back({at, button});
    return button;
  };
  const auto relative = workspace_files::relativeTo(file, root);
  if (!relative.empty()) {
    auto at = root;
    add(at, u8(at.filename().empty() ? at : at.filename()) + "  ›  ", true);
    for (const auto &part : relative.parent_path()) {
      at /= part;
      add(at, u8(part) + "  ›  ", true);
    }
  } else if (!file.empty()) {
    add(file.parent_path(), u8(file.parent_path()) + "  ›  ", false);
  }
  if (!name.empty()) add(file, name, true)->image(icon(fileIcon(file, sourceLanguage(file)), 14));
  current(previous);
  layout();
}

void Breadcrumb::colors(Fl_Color background, Fl_Color text, Fl_Color selected) {
  color(background);
  foreground = text;
  selection = selected;
  for (const auto &segment : segments) {
    segment.button->color(background);
    segment.button->labelcolor(text);
    segment.button->selection_color(selected);
  }
  redraw();
}

void Breadcrumb::resize(int X, int Y, int W, int H) {
  Fl_Widget::resize(X, Y, W, H);
  layout();
}

void Breadcrumb::layout() {
  int end = w() - inset;
  size_t first = segments.size();
  std::vector<int> widths;
  for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
    const auto *button = it->button;
    fl_font(button->labelfont(), button->labelsize());
    const int width = static_cast<int>(fl_width(button->label())) + (button->image() ? 22 : 8);
    if (width > end && !widths.empty()) break;
    widths.push_back(std::clamp(width, 1, std::max(1, end)));
    end -= widths.back();
    --first;
  }
  int left = x() + inset;
  for (size_t i = 0; i < segments.size(); ++i) {
    auto *button = segments[i].button;
    if (i < first) button->hide();
    else {
      const int width = widths[segments.size() - i - 1];
      button->resize(left, y(), width, h());
      button->show();
      left += width;
    }
  }
  redraw();
}
