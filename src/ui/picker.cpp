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
  std::vector<std::pair<std::string, std::string>> keys;
  std::vector<size_t> matching;
  std::optional<int> selected;
  bool loading;
  bool rankFiles;
  std::string notice;
  const char *loadingLabel;

  Picker(const char *title, std::vector<PickerRow> initial, bool loading, bool rankFiles,
         std::string notice, const char *loadingLabel)
      : loading(loading), rankFiles(rankFiles), notice(std::move(notice)), loadingLabel(loadingLabel) {
    window.copy_label(title);
    window.end();
    window.set_modal();
    window.callback([](Fl_Widget *, void *data) { static_cast<Picker *>(data)->window.hide(); }, this);
    list.format_char(0);
    list.clear_visible_focus();
    query.when(FL_WHEN_CHANGED);
    query.callback([](Fl_Widget *, void *data) { static_cast<Picker *>(data)->refresh(); }, this);
    list.when(FL_WHEN_RELEASE_ALWAYS);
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
    setRows(std::move(initial));
  }

  void setRows(std::vector<PickerRow> entries) {
    std::optional<int> previous;
    if (list.value() > 0 && static_cast<size_t>(list.value()) <= matching.size())
      previous = rows[matching[static_cast<size_t>(list.value() - 1)]].id;
    rows = std::move(entries);
    keys.clear();
    keys.reserve(rows.size());
    for (const auto &row : rows)
      keys.emplace_back(lowerAscii(row.label), lowerAscii(row.detail));
    refresh(previous);
  }

  void refresh(std::optional<int> previous = {}) {
    list.clear();
    matching.clear();
    std::istringstream input(lowerAscii(query.value()));
    std::vector<std::string> terms;
    for (std::string word; input >> word;) terms.push_back(std::move(word));
    std::vector<std::pair<int, size_t>> ranked;
    for (size_t i = 0; i < keys.size(); ++i) {
      const auto &[label, detail] = keys[i];
      int rank = 0;
      for (const auto &word : terms) {
        if (label == word) continue;
        if (label.starts_with(word)) rank += 1;
        else if (label.find(word) != label.npos) rank += 2;
        else if (detail.find(word) != detail.npos) rank += 3;
        else { rank = -1; break; }
      }
      if (rank < 0) continue;
      if (rankFiles && !terms.empty()) ranked.emplace_back(rank, i);
      else matching.push_back(i);
      if (matching.size() == 500) break;
    }
    if (!ranked.empty()) {
      const auto count = std::min<size_t>(500, ranked.size());
      std::partial_sort(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(count), ranked.end());
      for (size_t i = 0; i < count; ++i) matching.push_back(ranked[i].second);
    }
    int selection = 1;
    for (const auto index : matching) {
      const auto &row = rows[index];
      list.add((row.label + (row.detail.empty() ? "" : "    " + row.detail)).c_str());
      if (previous == row.id) selection = list.size();
    }
    if (list.size()) {
      list.value(selection);
      list.display(selection);
    }
    hint.copy_label(loading ? loadingLabel : !notice.empty() ? notice.c_str() :
                    matching.empty() ? tr("No matches") : tr("Up/Down: select    Enter: open or run    Esc: close"));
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
                        std::function<std::optional<PickerResults>()> loader,
                        bool rankFiles, std::string notice, const char *loadingLabel) {
  Fl_Widget_Tracker previous(Fl::focus());
  Picker picker(title, std::move(rows), static_cast<bool>(loader), rankFiles, std::move(notice),
                loadingLabel ? loadingLabel : tr("Scanning workspace..."));
  picker.window.show();
  picker.query.take_focus();
  while (picker.window.shown()) {
    if (loader) {
      if (auto loaded = loader()) {
        picker.loading = false;
        picker.notice = std::move(loaded->notice);
        picker.setRows(std::move(loaded->rows));
        loader = {};
      }
    }
    if (loader) Fl::wait(0.04);
    else Fl::wait();
  }
  if (previous.exists() && previous.widget()->visible_r()) previous.widget()->take_focus();
  return picker.selected;
}
