#include "app.hpp"

#include <FL/Fl_Menu_Button.H>

namespace {
fs::path documentPath(const fs::path &path) {
  std::error_code ec;
  const auto absolute = fs::absolute(path, ec).lexically_normal();
  if (ec) return absolute;
  // Keep the identity of a symlink selected as a file, but normalize aliases
  // of its parent so workspace operations find the corresponding Session.
  if (fs::is_regular_file(fs::symlink_status(absolute, ec))) {
    const auto real = fs::canonical(absolute, ec);
    if (!ec) return real;
  }
  const auto parent = fs::canonical(absolute.parent_path(), ec);
  return ec ? absolute : parent / absolute.filename();
}
}

std::string Doc::content() const {
  std::unique_ptr<char, decltype(&std::free)> bytes(text->text(), std::free);
  return std::string(bytes.get(), static_cast<size_t>(text->length()));
}

SourceSnapshot Doc::snapshot() const { return {id, rev, path, language(), content()}; }

Doc * App::current() {
  Fl_Widget *v = body->tabs->children() ? body->tabs->value() : nullptr;
  for (auto &d : docs)
    if (d->page == v) return d.get();
  return nullptr;
}

Doc * App::byId(int id) {
  for (auto &d : docs)
    if (d->id == id) return d.get();
  return nullptr;
}

Doc & App::addDoc(const fs::path &path, const FileData &data, SourceLanguage untitled) {
  auto owned = std::make_unique<Doc>();
  Doc &d = *owned;
  d.id = nextId++;
  d.path = path;
  if (path.empty()) {
    d.untitled = message("untitled-{0}", {std::to_string(untitledNo++)});
    d.untitledLanguage = untitled;
  }
  d.bom = data.bom;
  d.crlf = data.crlf;
  d.mixed = data.mixed;
  d.saved = data.text;
  d.lineCount = 1 + static_cast<int>(std::count(data.text.begin(), data.text.end(), '\n'));
  d.text = new Fl_Text_Buffer;
  d.style = new Fl_Text_Buffer;
  d.style->canUndo(0);
  d.text->canUndo(0); // loading must not enter the undo history
  d.text->text(data.text.c_str());
  d.text->canUndo(1);
  d.text->tab_distance(4);

  Fl_Group *tabs = body->tabs;
  int X = tabs->x(), Y = tabs->y() + TAB_H, W = tabs->w(), H = tabs->h() - TAB_H;
  Fl_Group::current(nullptr);
  d.page = new Fl_Group(X, Y, W, H);
  d.editor = new Editor(X, Y, W, H, d);
  d.page->end();
  d.page->resizable(d.editor);
  d.page->when(FL_WHEN_CLOSED);
  d.page->user_data(reinterpret_cast<void *>(static_cast<intptr_t>(d.id)));
  d.page->callback([](Fl_Widget *, void *p) {
    if (Fl::callback_reason() != FL_REASON_CLOSED) return;
    // deferred: we are still inside the tab widget event handler
    Fl::add_timeout(0.0, [](void *q) { instance->closeDoc(static_cast<int>(reinterpret_cast<intptr_t>(q))); }, p);
  });
  d.editor->buffer(d.text);
  d.editor->cursor_style(Fl_Text_Display::SIMPLE_CURSOR);
  d.editor->linenumber_align(FL_ALIGN_RIGHT);
  d.editor->linenumber_format("");
  // register after editor->buffer() so the style buffer updates before the display does
  d.text->add_modify_callback(modifiedCb, &d);
  tabs->add(d.page);
  docs.push_back(std::move(owned));
  highlight(d, false);
  applyView(d);
  refreshAll();
  selectDoc(d);
  return d;
}

void App::selectDoc(Doc &d) {
  body->tabs->value(d.page);
  tabChanged();
}

void App::tabChanged() {
  colorTabs();
  Doc *d = current();
  if (d) {
    d->editor->take_focus();
    if (d->checkedRev != d->rev) scheduleCheck();
    else Fl::remove_timeout(checkTimer, this);
  }
  revealCurrentFile();
  refreshAll();
}

void App::cycleTab(int dir) {
  int n = static_cast<int>(docs.size());
  Doc *d = current();
  if (!d || n < 2) return;
  for (int i = 0; i < n; ++i)
    if (docs[i].get() == d) {
      selectDoc(*docs[(i + dir + n) % n]);
      return;
    }
}

void App::newDoc(SourceLanguage language) { addDoc(fs::path(), FileData(), language); }

bool App::openFile(const fs::path &p, bool restoring) {
  std::error_code ec;
  const auto abs = documentPath(p);
  for (auto &d : docs)
    if (!d->path.empty() && samePath(d->path, abs)) {
      selectDoc(*d);
      if (!restoring) rememberFile(d->path);
      return true;
    }
  FileData data;
  std::string err;
  if (!readFile(abs, data, err)) {
    if (!restoring) error(tr("Cannot open file"), u8(abs) + "\n" + err);
    return false;
  }
  Doc &d = addDoc(abs, data);
  d.mtime = fs::last_write_time(abs, ec);
  if (!restoring) rememberFile(abs);
  return true;
}

void App::restoreTabs() {
  if (settings.workspace.empty() || !samePath(settings.workspace, workspace)) return;
  // Avoid allocating an unbounded set of buffers on startup. Reserve room for
  // the active file, even when it was near the end of the tab strip.
  std::uintmax_t remaining = 64u * 1024 * 1024;
  std::error_code status;
  const auto activeSize = fs::file_size(settings.activeSessionFile, status);
  auto reserve = !status && activeSize <= MAX_FILE_SIZE ? activeSize : 0;
  int activeId = 0;
  for (const auto &tab : settings.sessionTabs) {
    const bool active = tab.file == settings.activeSessionFile;
    if (active) reserve = 0;
    const auto size = fs::file_size(tab.file, status);
    if (status || size > MAX_FILE_SIZE || size > remaining - reserve || !openFile(tab.file, true)) continue;
    remaining -= size;
    if (auto *doc = current()) {
      jumpTo(*doc, tab.line, tab.byteColumn);
      if (active) activeId = doc->id;
    }
  }
  if (auto *active = byId(activeId)) selectDoc(*active);
}

void App::chooseOpen() {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
  fc.title(tr("Open File"));
  const auto filter = message("{0}\t*.{c,h,cc,cpp,cxx,hpp,hh,hxx,ixx,cppm}\n{1}\t*",
                              {tr("C/C++ sources"), tr("All files")});
  fc.filter(filter.c_str());
  std::string dir = u8(workspace);
  fc.directory(dir.c_str());
  int r = fc.show();
  if (r == 0) openFile(fromU8(fc.filename()));
  else if (r < 0) error(tr("Open failed"), fc.errmsg());
}

bool App::writeDoc(Doc &d, const fs::path &path, std::optional<fs::file_time_type> expected) {
  if (treeOperation) return false;
  std::string text = d.content();
  std::string out = d.bom ? "\xEF\xBB\xBF" : "";
  if (d.crlf) {
    for (char c : text) {
      if (c == '\n') out += '\r';
      out += c;
    }
  } else {
    out += text;
  }
  std::string err;
  if (!writeFile(path, out, err, expected)) {
    error(tr("Save failed"), message("{0}\n{1}\n\nYour changes are still in the editor.", {u8(path), err}));
    return false;
  }
  std::error_code ec;
  if (d.path != path) {
    d.diags.clear();
    d.baseStyles.clear();
    d.analysisStatus = AnalysisStatus::Pending;
    if (sourceLanguage(path) == SourceLanguage::None) analysis.close(d.id);
  }
  d.path = path;
  rememberFile(path);
  refreshGit();
  d.saved = text;
  d.modified = false;
  d.mtime = fs::last_write_time(path, ec);
  for (auto &other : docs) {
    // Saving a header can change diagnostics for other open files.
    ++other->rev;
    other->analysisStatus = AnalysisStatus::Pending;
    if (!other->diags.empty()) {
      other->diags.clear();
      highlight(*other, true);
    }
  }
  highlight(d, true);
  scheduleCheck();
  refreshAll();
  return true;
}

bool App::save(Doc &d) {
  if (treeOperation) return false;
  if (d.path.empty()) return saveAs(d);
  std::error_code ec;
  const auto now = fs::last_write_time(d.path, ec);
  if (ec == std::errc::no_such_file_or_directory) {
    fl_message_title(tr("File changed on disk"));
    if (fl_choice("%s", tr("Cancel"), tr("Save As"), nullptr,
                  escLabel(message("'{0}' is no longer available at its original path.", {d.name()})).c_str()) != 1)
      return false;
    return saveAs(d);
  }
  if (ec) {
    error(tr("Save failed"), u8(d.path) + "\n" + ec.message());
    return false;
  }
  if (now != d.mtime) {
    fl_message_title(tr("File changed on disk"));
    if (fl_choice("%s", tr("Cancel"), tr("Overwrite"), nullptr,
                  escLabel(message("'{0}' was modified by another program. Overwrite it?", {d.name()})).c_str()) != 1)
      return false;
  }
  return writeDoc(d, d.path, now);
}

bool App::saveAs(Doc &d) {
  if (treeOperation) return false;
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
  fc.title(tr("Save As"));
  fc.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM | Fl_Native_File_Chooser::NEW_FOLDER);
  const auto filter = message("{0}\t*.{c,h,cc,cpp,cxx,hpp,hh,hxx,ixx,cppm}\n{1}\t*",
                              {tr("C/C++ sources"), tr("All files")});
  fc.filter(filter.c_str());
  std::string dir = u8(d.path.empty() ? workspace : d.path.parent_path());
  auto name = d.name();
  if (d.path.empty() && !fromU8(name).has_extension()) {
    if (d.language() == SourceLanguage::C) name += ".c";
    if (d.language() == SourceLanguage::Cpp) name += ".cpp";
  }
  fc.directory(dir.c_str());
  fc.preset_file(name.c_str());
  int r = fc.show();
  if (r != 0) {
    if (r < 0) error(tr("Save As failed"), fc.errmsg());
    return false;
  }
  const auto p = documentPath(fromU8(fc.filename()));
  for (auto &other : docs)
    if (other.get() != &d && !other->path.empty() && samePath(other->path, p)) {
      error(tr("Save As failed"), tr("That file is open in another tab. Close that tab first."));
      return false;
    }
  if (!writeDoc(d, p)) return false;
  refreshTree(p.parent_path());
  treeReveal = workspace_files::relativeTo(p, workspace).empty() ? fs::path{} : p;
  return true;
}

void App::saveAll() {
  Doc *before = current();
  for (auto &d : docs) {
    if (!d->modified) continue;
    if (d->path.empty()) selectDoc(*d);
    if (!save(*d)) break;
  }
  if (before) selectDoc(*before);
}

bool App::confirmDiscard(Doc &d) {
  if (!d.modified) return true;
  selectDoc(d);
  fl_message_title(tr("Unsaved changes"));
  int c = fl_choice("%s", tr("Cancel"), tr("Save"), tr("Discard"),
                    escLabel(message("'{0}' has unsaved changes.", {d.name()})).c_str());
  if (c == 1) return save(d);
  return c == 2;
}

void App::removeDoc(Doc &d) {
  size_t i = 0;
  while (i < docs.size() && docs[i].get() != &d) ++i;
  analysis.close(d.id);
  d.text->remove_modify_callback(modifiedCb, &d);
  Fl::focus(nullptr);
  body->tabs->remove(d.page);
  delete d.page; // destroy the editor before its buffers
  delete d.text;
  delete d.style;
  docs.erase(docs.begin() + static_cast<std::ptrdiff_t>(i));
  if (!docs.empty()) selectDoc(*docs[std::min(i, docs.size() - 1)]);
  refreshAll();
}

void App::closeDoc(int id) {
  Doc *d = byId(id);
  if (d && confirmDiscard(*d)) {
    Doc *again = byId(id);
    if (again) removeDoc(*again);
  }
}

void App::closeOtherDocs(int id) {
  auto *keep = byId(id);
  if (!keep) return;
  const int active = current() ? current()->id : id;
  for (const auto &doc : docs) {
    if (doc->id == id || confirmDiscard(*doc)) continue;
    if (auto *previous = byId(active)) selectDoc(*previous);
    return;
  }
  for (int i = static_cast<int>(docs.size()) - 1; i >= 0; --i)
    if (docs[static_cast<size_t>(i)]->id != id) removeDoc(*docs[static_cast<size_t>(i)]);
  selectDoc(*keep);
}

void App::tabContext(Fl_Widget *page) {
  const auto id = static_cast<int>(reinterpret_cast<intptr_t>(page->user_data()));
  auto *group = Fl_Group::current();
  Fl_Group::current(nullptr);
  Fl_Menu_Button popup(0, 0, 0, 0);
  Fl_Group::current(group);
  popup.color(uiColor(MenuBg));
  popup.selection_color(uiColor(SelectionBg));
  popup.add(tr("Close"), 0, nullptr, nullptr);
  popup.add(tr("Close Other Tabs"), 0, nullptr, nullptr, docs.size() < 2 ? FL_MENU_INACTIVE : 0);
  const bool pointer = Fl::event() == FL_PUSH;
  const int x = pointer ? Fl::event_x() : body->tabs->x() + PAD;
  const int y = pointer ? Fl::event_y() : body->tabs->y() + TAB_H;
  if (const auto *picked = popup.menu_end()->pulldown(x, y, 0, 0, nullptr, &popup)) {
    // Closing a tab mutates the widget dispatching this event.
    const bool others = picked != popup.menu();
    auto *request = new std::pair<int, bool>{id, others};
    Fl::add_timeout(0, [](void *data) {
      const std::unique_ptr<std::pair<int, bool>> selected(static_cast<std::pair<int, bool> *>(data));
      if (selected->second) instance->closeOtherDocs(selected->first);
      else instance->closeDoc(selected->first);
    }, request);
  }
}

void App::reorderTabs(int from, int to) {
  auto *tabs = body->tabs;
  if (from == to || from < 0 || to < 0 || from >= tabs->children() || to >= tabs->children()) return;
  tabs->insert(*docs[from]->page, to > from ? to + 1 : to);
  if (from < to) std::rotate(docs.begin() + from, docs.begin() + from + 1, docs.begin() + to + 1);
  else std::rotate(docs.begin() + to, docs.begin() + from, docs.begin() + from + 1);
}

bool App::closeAll(bool rememberTabs) {
  const auto active = current() ? current()->id : 0;
  for (auto &d : docs)
    if (!confirmDiscard(*d)) return false;
  if (rememberTabs) {
    settings.sessionTabs.clear();
    settings.activeSessionFile.clear();
    for (const auto &doc : docs) {
      std::error_code status;
      if (doc->path.empty() || !fs::is_regular_file(doc->path, status)) continue;
      if (settings.sessionTabs.size() == Settings::sessionTabLimit) {
        if (doc->id != active) continue;
        settings.sessionTabs.pop_back();
      }
      const int pos = doc->editor->sourceCursor();
      const int start = doc->text->line_start(pos);
      settings.sessionTabs.push_back({doc->path, doc->text->count_lines(0, start) + 1, pos - start + 1});
      if (doc->id == active) settings.activeSessionFile = doc->path;
    }
  }
  while (!docs.empty()) removeDoc(*docs.back());
  return true;
}

void App::quit() {
  if (treeOperation || (Fl::modal() && Fl::modal() != win)) return;
  if (!closeAll(true)) return;
  Fl::remove_timeout(checkTimer, this);
  saveSettings();
  analysis.stop();
  findWin->hide();
  win->hide();
}

void App::moveOpenDocuments(const fs::path &from, const fs::path &to) {
  const auto move = [&](fs::path &path) {
    const auto suffix = workspace_files::relativeTo(path, from);
    if (suffix.empty()) return false;
    path = suffix == "." ? to : to / suffix;
    return true;
  };
  bool changed = false;
  for (auto &doc : docs) {
    const auto previous = doc->path;
    if (!move(doc->path)) continue;
    if (debugCoordinatesInUse()) {
      editedDebugSources.insert(previous);
      editedDebugSources.insert(doc->path);
    }
    analysis.close(doc->id);
    ++doc->rev;
    doc->diags.clear();
    doc->baseStyles.clear();
    doc->analysisStatus = AnalysisStatus::Pending;
    // Keep the last known disk timestamp so saving still detects external edits.
    highlight(*doc, true);
    changed = true;
  }
  for (auto &path : settings.recentFiles) move(path);
  auto &recent = settings.recentFiles;
  std::set<fs::path> seen;
  settings.recentFiles.erase(std::remove_if(recent.begin(), recent.end(), [&](const auto &path) {
    return !seen.insert(path).second;
  }), recent.end());
  for (auto &point : breakpoints) move(point.file);
  for (auto &location : navigationHistory) move(location.file);
  if (changed) {
    refreshAll();
    scheduleCheck();
  }
}

void App::reconcileDeletedDocuments(const fs::path &from) {
  std::vector<int> removed;
  for (auto &doc : docs) {
    if (workspace_files::relativeTo(doc->path, from).empty()) continue;
    std::error_code ec;
    const auto status = fs::symlink_status(doc->path, ec);
    if (ec != std::errc::no_such_file_or_directory && (ec || fs::exists(status))) continue;
    if (!doc->modified) {
      removed.push_back(doc->id);
      continue;
    }
    doc->untitled = doc->name();
    doc->untitledLanguage = doc->language();
    doc->path.clear();
    doc->mtime = {};
    analysis.close(doc->id);
    ++doc->rev;
    doc->diags.clear();
    doc->baseStyles.clear();
    doc->analysisStatus = AnalysisStatus::Pending;
    highlight(*doc, true);
  }
  const auto active = current() ? current()->id : 0;
  for (int id : removed) removeDoc(*byId(id));
  if (!removed.empty())
    if (auto *doc = byId(active)) selectDoc(*doc);
  refreshAll();
  scheduleCheck();
}
