#include "app.hpp"
#include "picker.hpp"

void App::goToDefinition() {
  auto *doc = current();
  if (!doc) return;
  definitionPosition = doc->editor->sourceCursor();
  analysis.findDefinition(doc->snapshot(), definitionPosition, ++definitionRequest);
}

void App::definitionReady(const AnalysisResult &result, Doc &source) {
  const auto currentRequest = [&] {
    return result.definition->request == definitionRequest &&
           current() == &source && source.rev == result.revision &&
           source.editor->sourceCursor() == definitionPosition;
  };
  if (!currentRequest() || (Fl::modal() && Fl::modal() != win)) return;

  const auto status = [&](const char *text) {
    stCheck->copy_label(text);
    stCheck->redraw();
  };
  auto &locations = result.definition->locations;
  if (locations.empty()) {
    status(result.status == AnalysisStatus::Ready ? tr("No definition found") : tr("Definition lookup unavailable"));
    return;
  }
  size_t selected = 0;
  if (locations.size() > 1) {
    std::vector<PickerRow> rows;
    for (size_t i = 0; i < locations.size(); ++i) {
      const auto &location = locations[i];
      const auto relative = workspace_files::relativeTo(location.file, workspace);
      auto label = u8(relative.empty() ? location.file : relative);
      rows.push_back({static_cast<int>(i), std::move(label), message("Line {0}", {std::to_string(location.line + 1)})});
    }
    const auto picked = pick(tr("Definitions"), std::move(rows));
    if (!picked || !currentRequest()) return;
    selected = static_cast<size_t>(*picked);
  }
  const auto &location = locations[selected];
  const int originStart = source.text->line_start(definitionPosition);
  EditorLocation origin{source.id, source.text->count_lines(0, originStart) + 1,
                        definitionPosition - originStart + 1, source.path};

  auto *target = location.documentId ? byId(location.documentId) : nullptr;
  if (location.documentId && (!target || target->rev != location.revision)) {
    status(tr("Definition location is out of date"));
    return;
  }
  if (!target) {
    for (const auto &doc : docs)
      if (!doc->path.empty() && samePath(doc->path, location.file)) {
        target = doc.get();
        break;
      }
    if (target) {
      std::error_code error;
      const auto stamp = fs::last_write_time(target->path, error);
      if (target->modified || error || stamp != target->mtime) {
        status(tr("Definition location is out of date"));
        return;
      }
    }
  }
  if (!target) {
    if (!openFile(location.file)) return;
    target = current();
  }
  if (!target) return;
  const int start = target->text->skip_lines(0, location.line);
  const int end = target->text->line_end(start);
  int pos = start;
  if (location.utf8) {
    pos = target->text->utf8_align(start + std::min(end - start, location.character));
  } else {
    int remaining = location.character;
    while (pos < end && remaining > 0) {
      const int next = target->text->next_char(pos);
      const int units = next - pos == 4 ? 2 : 1;
      if (remaining < units) break;
      remaining -= units;
      pos = next;
    }
  }
  if (target == &source && pos == definitionPosition) return;
  if (navigationHistory.size() == 64) navigationHistory.erase(navigationHistory.begin());
  navigationHistory.push_back(std::move(origin));
  if (current() != target) selectDoc(*target);
  target->editor->selectSource(pos, pos);
  target->editor->take_focus();
  updateStatus();
}

void App::navigateBack() {
  while (!navigationHistory.empty()) {
    const auto location = std::move(navigationHistory.back());
    navigationHistory.pop_back();
    if (auto *doc = byId(location.id)) {
      selectDoc(*doc);
      jumpTo(*doc, location.line, location.byteColumn);
      return;
    }
    std::error_code status;
    if (!location.file.empty() && fs::is_regular_file(location.file, status) && openFile(location.file)) {
      if (auto *doc = current()) jumpTo(*doc, location.line, location.byteColumn);
      return;
    }
  }
}
