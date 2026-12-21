#include "picker.hpp"

#include "file_io.hpp"
#include "i18n.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>

#include <algorithm>
#include <sstream>

namespace {
class Search : public Fl_Input {
public:
  using Fl_Input::Fl_Input;
  std::function<bool(int)> navigate;

  int handle(int event) override {
    if (event == FL_KEYBOARD && navigate && navigate(Fl::event_key())) return 1;
    return Fl_Input::handle(event);
  }
};

struct Picker {
  Fl_Double_Window window{690, 388};
  Search query{12, 12, 666, 30};
  Fl_Hold_Browser list{12, 48, 666, 300};
  Fl_Box hint{12, 350, 666, 30};
  std::vector<PickerRow> rows;
  std::vector<size_t> matching;
  std::optional<int> selected;
  bool loading;

  Picker(const char *title, std::vector<PickerRow> initial, bool loading)
      : rows(std::move(initial)), loading(loading) {
    window.copy_label(title);
    window.end();
    window.set_modal();
    window.callback([](Fl_Widget *, void *data) { static_cast<Picker *>(data)->window.hide(); }, this);
    list.format_char(0);
    list.clear_visible_focus();
    query.when(FL_WHEN_CHANGED);
    query.callback([](Fl_Widget *, void *data) { static_cast<Picker *>(data)->refresh(); }, this);
    list.when(FL_WHEN_RELEASE);
    list.callback([](Fl_Widget *, void *data) {
      auto &self = *static_cast<Picker *>(data);
      if (Fl::event_clicks()) self.confirm();
      else self.query.take_focus();
    }, this);
    query.navigate = [this](int key) {
      if (key == FL_Escape) window.hide();
      else if (key == FL_Enter || key == FL_KP_Enter) confirm();
      else if (key == FL_Up || key == FL_Down || key == FL_Page_Up || key == FL_Page_Down) {
        if (list.size()) {
          int step = key == FL_Up ? -1 : key == FL_Down ? 1 : key == FL_Page_Up ? -12 : 12;
          int next = std::clamp(list.value() + step, 1, list.size());
          list.value(next);
          list.display(next);
        }
      } else return false;
      return true;
    };
    refresh();
  }

  void refresh() {
    list.clear();
    matching.clear();
    std::istringstream input(lowerAscii(query.value()));
    std::vector<std::string> terms;
    for (std::string word; input >> word;) terms.push_back(std::move(word));
    for (size_t i = 0; i < rows.size(); ++i) {
      const auto &row = rows[i];
      const auto searchable = lowerAscii(row.label + ' ' + row.detail);
      if (!std::all_of(terms.begin(), terms.end(), [&](const auto &word) {
            return searchable.find(word) != std::string::npos;
          }))
        continue;
      matching.push_back(i);
      list.add((row.label + (row.detail.empty() ? "" : "    " + row.detail)).c_str());
      if (matching.size() == 500) break;
    }
    if (list.size()) list.value(1);
    hint.copy_label(loading ? tr("Scanning workspace...") : matching.empty() ? tr("No matches") :
                    tr("Up/Down: select    Enter: open or run    Esc: close"));
  }

  void confirm() {
    int item = list.value() - 1;
    if (item < 0 || static_cast<size_t>(item) >= matching.size()) return;
    const auto &row = rows[matching[item]];
    if (!row.enabled) {
      hint.copy_label(tr("This command is not available in the current context."));
      return;
    }
    selected = row.id;
    window.hide();
  }
};
}

std::optional<int> pick(const char *title, std::vector<PickerRow> rows,
                        std::function<std::optional<std::vector<PickerRow>>()> loader) {
  auto *previous = Fl::focus();
  Picker picker(title, std::move(rows), static_cast<bool>(loader));
  picker.window.show();
  picker.query.take_focus();
  while (picker.window.shown()) {
    if (loader) {
      if (auto loaded = loader()) {
        picker.rows = std::move(*loaded);
        picker.loading = false;
        picker.refresh();
        loader = {};
      }
    }
    if (loader) Fl::wait(0.04);
    else Fl::wait();
  }
  if (previous && previous->visible_r()) previous->take_focus();
  return picker.selected;
}
