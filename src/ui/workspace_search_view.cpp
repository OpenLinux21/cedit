#include "app.hpp"
#include "picker.hpp"

void App::findInFiles() {
  std::string text, filter;
  {
    Fl_Widget_Tracker previous(Fl::focus());
    Fl_Double_Window dialog(560, 140, tr("Find in Files"));
    Fl_Input needle(150, 12, 398, 28, tr("Find text:"));
    Fl_Input paths(150, 48, 398, 28, tr("Path contains:"));
    Fl_Button cancel(342, 96, 100, 32, tr("Cancel"));
    Fl_Return_Button search(450, 96, 98, 32, tr("Search"));
    dialog.end();
    dialog.set_modal();
    cancel.callback([](Fl_Widget *, void *data) { static_cast<Fl_Window *>(data)->hide(); }, &dialog);
    bool accepted = false;
    search.callback([](Fl_Widget *widget, void *data) {
      *static_cast<bool *>(data) = true;
      widget->window()->hide();
    }, &accepted);
    int start = 0, end = 0;
    if (auto *doc = current(); doc && doc->editor->sourceSelection(start, end)) {
      std::unique_ptr<char, decltype(&std::free)> selection(doc->text->text_range(start, end), std::free);
      if (!std::strchr(selection.get(), '\n')) needle.value(selection.get());
    }
    dialog.show();
    needle.take_focus();
    needle.insert_position(needle.size(), 0);
    while (dialog.shown()) Fl::wait();
    if (previous.exists() && previous.widget()->visible_r()) previous.widget()->take_focus();
    if (!accepted || !needle.size()) return;
    text = needle.value();
    filter = paths.value();
  }

  using namespace std::chrono_literals;
  const auto root = workspace;
  const auto cached = freshFileIndex();
  workspace_files::TextSearch result;
  bool started = false;
  const auto loader = [&]() -> std::optional<PickerResults> {
    if (!started) {
      if (textSearch.valid() && textSearch.wait_for(0s) != std::future_status::ready) return {};
      // Reassigning a ready future discards the previous, cancelled search.
      cancelTextSearch = std::make_shared<std::atomic<bool>>(false);
      textSearch = std::async(std::launch::async, [root, cached, text, filter, cancel = cancelTextSearch] {
        if (cached) return workspace_files::searchFiles(root, *cached, text, filter, *cancel);
        const auto index = workspace_files::indexFiles(root, *cancel);
        return workspace_files::searchFiles(root, index, text, filter, *cancel);
      });
      started = true;
    }
    if (textSearch.wait_for(0s) != std::future_status::ready) return {};
    try {
      result = textSearch.get();
    } catch (const std::exception &) {
      return PickerResults{{}, tr("Workspace search failed")};
    }
    PickerResults output;
    if (result.incomplete) output.notice = tr("Search results are incomplete; narrow the search");
    for (size_t i = 0; i < result.matches.size(); ++i) {
      const auto &match = result.matches[i];
      auto location = u8(match.file.lexically_relative(root)) + ':' + std::to_string(match.line);
      output.rows.push_back({static_cast<int>(i), std::move(location), match.preview});
    }
    return output;
  };
  const auto selected = pick(tr("Workspace Search Results"), {}, loader, false, {}, tr("Searching workspace..."));
  if (started) *cancelTextSearch = true;
  if (!selected || workspace != root) return;
  const auto &match = result.matches[static_cast<size_t>(*selected)];
  Doc *doc = nullptr;
  for (const auto &candidate : docs)
    if (!candidate->path.empty() && samePath(candidate->path, match.file)) {
      doc = candidate.get();
      break;
    }
  if (!doc) {
    if (!openFile(match.file)) return;
    doc = current();
  }
  if (!doc) return;
  std::error_code status;
  const auto stamp = fs::last_write_time(doc->path, status);
  if (!doc->modified && !status && stamp == doc->mtime) {
    const int start = doc->text->skip_lines(0, match.line - 1);
    const int column = match.column - 1;
    const int width = doc->text->line_end(start) - start;
    if (column <= width && text.size() <= static_cast<size_t>(width - column)) {
      const int begin = start + column, end = begin + static_cast<int>(text.size());
      if (doc->text->utf8_align(begin) == begin && doc->text->utf8_align(end) == end) {
        std::unique_ptr<char, decltype(&std::free)> candidate(doc->text->text_range(begin, end), std::free);
        if (text == candidate.get()) {
          if (doc != current()) selectDoc(*doc);
          doc->editor->selectSource(begin, end);
          doc->editor->take_focus();
          updateStatus();
          return;
        }
      }
    }
  }
  fl_message_title(tr("Find in Files"));
  fl_message("%s", tr("The match is out of date. Save any changes and search again."));
}
