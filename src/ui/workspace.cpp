#include "app.hpp"
#include "icons.hpp"

void Tree::setArrowColor(Fl_Color color) {
  const auto arrow = [color](bool down) {
    constexpr int size = 10;
    auto *pixels = new unsigned char[size * size * 4]{};
    unsigned char red, green, blue;
    Fl::get_color(color, red, green, blue);
    for (int i = 0; i < 7; ++i) {
      for (int thickness = 0; thickness < 2; ++thickness) {
        const int a = 1 + i;
        const int b = 2 + std::min(i, 6 - i) + thickness;
        auto *pixel = pixels + 4 * (down ? b * size + a : a * size + b);
        pixel[0] = red;
        pixel[1] = green;
        pixel[2] = blue;
        pixel[3] = 255;
      }
    }
    auto image = std::make_unique<Fl_RGB_Image>(pixels, size, size, 4);
    image->alloc_array = 1;
    return image;
  };
  auto right = arrow(false);
  auto down = arrow(true);
  openicon(right.get());
  closeicon(down.get());
  expandArrow = std::move(right);
  collapseArrow = std::move(down);
}

void Tree::hover(Fl_Tree_Item *item) {
  if (hovered == item) return;
  if (hovered) hovered->labelbgcolor(0xffffffff);
  hovered = item;
  if (hovered) hovered->labelbgcolor(fl_color_average(selection_color(), color(), 0.26f));
  redraw();
}

void App::forgetChildren(Fl_Tree_Item *it) {
  for (int i = 0; i < it->children(); ++i) {
    auto *child = it->child(i);
    forgetChildren(child);
    const auto node = nodes.find(child);
    if (node == nodes.end()) continue;
    if (node->second.loaded) treeMonitor->forget(node->second.path);
    treeItems.erase(node->second.path);
    nodes.erase(node);
  }
}

void App::removeTreeItem(Fl_Tree_Item *item) {
  auto *tree = body->tree;
  static_cast<Tree *>(tree)->hover(nullptr);
  for (auto *ancestor = tree->get_item_focus(); ancestor; ancestor = ancestor->parent()) {
    if (ancestor != item) continue;
    tree->set_item_focus(item->parent());
    break;
  }
  const auto node = nodes.find(item);
  if (node != nodes.end()) {
    forgetChildren(item);
    if (node->second.loaded) treeMonitor->forget(node->second.path);
    treeItems.erase(node->second.path);
    nodes.erase(node);
  }
  tree->remove(item);
}

void App::requestDirectory(Fl_Tree_Item *item) {
  const auto node = nodes.find(item);
  if (node == nodes.end() || !node->second.dir) return;
  node->second.loaded = true;
  node->second.listed = false;
  treeMonitor->refresh(node->second.path);
}

void App::refreshGit() {
  if (!workspace.empty() && gitRefreshDue == std::chrono::steady_clock::time_point{})
    gitRefreshDue = std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
}

void App::labelTreeItem(Fl_Tree_Item *item) {
  const auto &path = nodes.at(item).path;
  auto label = u8(path.filename().empty() ? path : path.filename());
  const auto status = gitStatus.files.find(path);
  if (status != gitStatus.files.end()) {
    auto code = status->second;
    if (code.front() == ' ') code.erase(0, 1);
    if (code.back() == ' ') code.pop_back();
    label += "  [" + code + ']';
  }
  if (std::string_view(item->label()) != label) item->label(label.c_str());
}

void App::updateGit() {
  using namespace std::chrono_literals;
  if (gitJob.valid()) {
    if (gitJob.wait_for(0s) != std::future_status::ready) return;
    auto result = gitJob.get();
    if (gitJobGeneration == workspaceGeneration) {
      if (!result.metadata.empty() && result.metadata != gitStatus.metadata)
        treeMonitor->refresh(result.metadata);
      auto old = std::move(gitStatus.files);
      gitStatus = std::move(result);
      bool changed = false;
      const auto relabel = [&](const fs::path &path) {
        if (const auto found = treeItems.find(path); found != treeItems.end()) {
          labelTreeItem(found->second);
          changed = true;
        }
      };
      for (const auto &[path, code] : old)
        if (!gitStatus.files.contains(path)) relabel(path);
      for (const auto &[path, code] : gitStatus.files) {
        const auto before = old.find(path);
        if (before == old.end() || before->second != code) relabel(path);
      }
      if (changed) {
        body->tree->recalc_tree();
        body->tree->redraw();
      }
      updateStatus();
    }
  }
  if (gitRefreshDue == std::chrono::steady_clock::time_point{} ||
      std::chrono::steady_clock::now() < gitRefreshDue) return;
  gitRefreshDue = {};
  gitJobGeneration = workspaceGeneration;
  gitJob = std::async(std::launch::async, project::readGitStatus, workspace, gitStatus.root, gitStatus.metadata);
}

bool App::applyListing(const fs::path &directory, const workspace_files::Listing &listing) {
  const auto found = treeItems.find(directory);
  if (found == treeItems.end()) return false;
  auto *parent = found->second;
  nodes.at(parent).listed = true;
  auto *tree = body->tree;
  if (listing.error && listing.error != std::errc::no_such_file_or_directory &&
      listing.error != std::errc::not_a_directory) {
    // Keep an existing view on a transient failure; only label an empty branch.
    if (parent->children() == 0) {
      tree->add(parent, tr("(Unreadable directory)"));
      return true;
    }
    if (parent->children() == 1 && !nodes.count(parent->child(0)) &&
             std::string_view(parent->child(0)->label()) != tr("(Unreadable directory)")) {
      parent->child(0)->label(tr("(Unreadable directory)"));
      return true;
    }
    return false;
  }

  std::map<fs::path, bool> desired;
  if (!listing.error)
    for (const auto &entry : listing.entries) desired.emplace(entry.path, entry.directory);
  bool changed = false;
  auto *selected = tree->first_selected_item();
  bool selectionRemoved = false;
  for (int i = parent->children() - 1; i >= 0; --i) {
    auto *child = parent->child(i);
    const auto node = nodes.find(child);
    if (node != nodes.end()) {
      const auto wanted = desired.find(node->second.path);
      if (wanted != desired.end() && wanted->second == node->second.dir) continue;
      for (auto *ancestor = selected; ancestor; ancestor = ancestor->parent()) {
        if (ancestor != child) continue;
        selectionRemoved = true;
        selected = nullptr;
        break;
      }
    }
    removeTreeItem(child);
    changed = true;
  }
  if (selectionRemoved) tree->select_only(parent, 0);

  std::map<Fl_Tree_Item *, int> positions;
  for (int i = 0; i < parent->children(); ++i) positions.emplace(parent->child(i), i);
  int index = 0;
  if (!listing.error) for (const auto &entry : listing.entries) {
    const auto existing = treeItems.find(entry.path);
    Fl_Tree_Item *child;
    if (existing == treeItems.end()) {
      const auto end = parent->children();
      child = tree->insert(parent, entry.name.c_str(), end);
      child->usericon(icon(entry.directory ? Icon::Folder : fileIcon(entry.path, sourceLanguage(entry.path))));
      nodes.emplace(child, Node{entry.path, entry.directory, false});
      if (gitStatus.files.contains(entry.path)) labelTreeItem(child);
      treeItems.emplace(entry.path, child);
      if (entry.directory) {
        tree->add(child, "…");
        tree->close(child, 0);
      }
      positions.emplace(child, end);
      changed = true;
    } else {
      child = existing->second;
    }
    const auto before = positions.at(child);
    if (before != index) {
      positions[parent->child(index)] = before;
      parent->swap_children(index, before);
      changed = true;
    }
    positions.erase(child);
    ++index;
  }
  return changed;
}

void App::loadTree() {
  auto *tree = body->tree;
  static_cast<Tree *>(tree)->hover(nullptr);
  tree->clear();
  nodes.clear();
  treeItems.clear();
  treeClipboard.clear();
  treeCut = false;
  treeMonitor = std::make_unique<workspace_files::Monitor>();
  std::string name = u8(workspace.filename());
  if (name.empty()) name = u8(workspace);
  // Adding a child creates FLTK's implicit root after clear().
  tree->remove(tree->add("…"));
  tree->root_label(name.c_str());
  auto *root = tree->root();
  root->usericon(icon(Icon::Folder));
  nodes[root] = {workspace, true, false};
  treeItems[workspace] = root;
  tree->set_item_focus(nullptr);
  tree->vposition(0);
  tree->hposition(0);
  requestDirectory(root);
  revealCurrentFile();
}

void App::revealCurrentFile() {
  const auto *doc = current();
  const auto relative = doc ? workspace_files::relativeTo(doc->path, workspace) : fs::path{};
  treeReveal = relative.empty() ? fs::path{} : doc->path;
  advanceTreeReveal();
}

void App::advanceTreeReveal() {
  if (treeReveal.empty() || !treeMonitor) return;
  auto *tree = body->tree;
  auto path = workspace;
  auto *parent = tree->root();
  for (const auto &part : treeReveal.lexically_relative(workspace)) {
    if (!nodes.at(parent).dir) break;
    tree->open(parent, 0);
    if (!nodes.at(parent).loaded) requestDirectory(parent);
    if (!nodes.at(parent).listed) return;
    path /= part;
    const auto item = treeItems.find(path);
    if (item == treeItems.end()) break;
    parent = item->second;
  }
  if (path == treeReveal && nodes.at(parent).path == treeReveal) {
    if (nodes.at(parent).dir) {
      tree->open(parent, 0);
      if (!nodes.at(parent).loaded) requestDirectory(parent);
    }
    tree->select_only(parent, 0);
    tree->set_item_focus(parent);
    tree->calc_tree();
    if (!tree->displayed(parent)) tree->show_item_middle(parent);
    tree->redraw();
  }
  treeReveal.clear();
}

void App::refreshTree(const fs::path &directory) {
  if (!treeMonitor) return;
  if (!directory.empty()) {
    const auto item = treeItems.find(directory);
    if (item != treeItems.end() && nodes.at(item->second).loaded) requestDirectory(item->second);
    return;
  }
  for (const auto &[path, item] : treeItems)
    if (nodes.at(item).loaded) treeMonitor->refresh(path);
}

void App::updateTreePaths(Fl_Tree_Item *item, const fs::path &path) {
  auto &node = nodes.at(item);
  treeItems.erase(node.path);
  if (node.loaded) treeMonitor->forget(node.path);
  node.path = path;
  labelTreeItem(item);
  if (!node.dir) item->usericon(icon(fileIcon(path, sourceLanguage(path))));
  treeItems[path] = item;
  if (node.loaded) requestDirectory(item);
  for (int i = 0; i < item->children(); ++i) {
    auto *child = item->child(i);
    const auto found = nodes.find(child);
    if (found != nodes.end()) updateTreePaths(child, path / found->second.path.filename());
  }
}

void App::moveTreeItem(const fs::path &from, const fs::path &to) {
  const auto source = treeItems.find(from);
  const auto destination = treeItems.find(to.parent_path());
  if (source == treeItems.end() || destination == treeItems.end()) return;
  auto *item = source->second;
  auto *parent = destination->second;
  const auto replaced = treeItems.find(to);
  if (replaced != treeItems.end() && replaced->second != item) removeTreeItem(replaced->second);
  if (item->parent() != parent && item->move_into(parent, parent->children()) != 0) return;
  item->label(u8(to.filename()).c_str());
  updateTreePaths(item, to);
  requestDirectory(parent);
  body->tree->recalc_tree();
  body->tree->redraw();
}

void App::treeTimer(void *data) {
  auto &app = *static_cast<App *>(data);
  Fl::repeat_timeout(0.06, treeTimer, data);
  if (app.treePrompt || (Fl::modal() && Fl::modal() != app.win)) return;
  const bool wasWorking = app.treeOperation.has_value();
  app.finishTreeOperation();
  if (wasWorking && !app.treeOperation) app.updateToolbar();
  if (!app.treeMonitor || app.treeOperation) return;
  app.updateGit();
  const auto changes = app.treeMonitor->take();
  if (changes.empty()) return;
  app.refreshGit();
  auto *tree = app.body->tree;
  fs::path anchor;
  int anchorOffset = 0;
  if (tree->vposition() > 0) {
    for (auto *item = tree->first_visible_item(); item; item = tree->next_visible_item(item, FL_Down)) {
      if (item->y() + item->h() <= tree->y()) continue;
      const auto node = app.nodes.find(item);
      if (node == app.nodes.end()) continue;
      anchor = node->second.path;
      anchorOffset = item->y() - tree->y();
      break;
    }
  }
  bool changed = false;
  // Process parents first; removing a branch invalidates any queued child listing.
  for (const auto &[path, listing] : changes) changed = app.applyListing(path, listing) || changed;
  if (changed) {
    app.quickIndexedAt = {};
    tree->recalc_tree();
    const auto item = app.treeItems.find(anchor);
    if (item != app.treeItems.end()) {
      tree->calc_tree();
      tree->show_item(item->second, anchorOffset);
    }
    tree->redraw();
  }
  app.advanceTreeReveal();
}

void App::activate(Fl_Tree_Item *item, bool toggleDir) {
  auto n = nodes.find(item);
  if (n == nodes.end()) return;
  if (n->second.dir) {
    if (toggleDir) body->tree->open_toggle(item, 1);
  } else {
    fs::path p = n->second.path;
    openFile(p);
  }
}

void App::treeEvent() {
  Fl_Tree *tree = body->tree;
  Fl_Tree_Item *item = tree->callback_item();
  if (!item) return;
  switch (tree->callback_reason()) {
    case FL_TREE_REASON_OPENED: {
      auto n = nodes.find(item);
      if (n != nodes.end() && !n->second.loaded) requestDirectory(item);
      break;
    }
    case FL_TREE_REASON_SELECTED:
    case FL_TREE_REASON_RESELECTED:
      treeReveal.clear();
      if (Fl::event() == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE && Fl::event_clicks())
        activate(item, true);
      break;
    default: break;
  }
}

bool App::setWorkspace(const fs::path &p) {
  if (treeOperation) return false;
  std::error_code ec;
  fs::path abs = fs::canonical(p, ec);
  if (ec || !fs::is_directory(abs, ec)) {
    error(tr("Cannot open workspace"), message("{0}\nNot an accessible directory", {u8(p)}));
    return false;
  }
  if (debugActive()) debugCommand(CMD_DEBUG_STOP);
  breakpoints.clear();
  installedBreakpoints.clear();
  workspace = abs;
  navigationHistory.clear();
  if (cancelQuickIndex) *cancelQuickIndex = true;
  indexedFiles.reset();
  quickIndexedAt = {};
  ++workspaceGeneration;
  gitStatus = {};
  refreshGit();
  projectModel.reset();
  inspectProject();
  configureAnalysis(workspace == settings.workspace ? settings.compilationDirectory : fs::path{});
  loadTree();
  updateStatus();
  updateToolbar();
  return true;
}

void App::configureAnalysis(fs::path directory) {
  std::error_code ec;
  customCompilationDirectory = directory.is_absolute() &&
                              fs::is_regular_file(directory / "compile_commands.json", ec);
  if (customCompilationDirectory)
    compilationDirectory = std::move(directory);
  else if (projectModel && !projectModel->database.empty())
    compilationDirectory = projectModel->database.parent_path();
  else if (fs::is_regular_file(workspace / "compile_commands.json", ec))
    compilationDirectory.clear(); // keep clangd's normal per-file discovery
  else if (fs::is_regular_file(workspace / "build" / "compile_commands.json", ec))
    compilationDirectory = workspace / "build";
  else
    compilationDirectory.clear();
  const auto configuration = !customCompilationDirectory && projectModel &&
                             projectModel->system == project::System::CMake
                           ? projectModel->configuration : std::string{};
  analysis.workspace(workspace, compilationDirectory, configuration);
  for (auto &doc : docs) {
    ++doc->rev;
    doc->diags.clear();
    doc->analysisStatus = AnalysisStatus::Pending;
    highlight(*doc, true);
  }
  if (current()) {
    scheduleCheck();
    refreshProblems();
  }
}

void App::chooseDatabase() {
  fl_message_title(tr("Compilation Database"));
  const int choice = fl_choice("%s", tr("Cancel"), tr("Choose Directory"), tr("Automatic"),
      tr("Select the directory containing compile_commands.json, or use automatic discovery."));
  if (choice == 2) {
    configureAnalysis();
  } else if (choice == 1) {
    Fl_Native_File_Chooser dialog(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
    dialog.title(tr("Select Compilation Database Directory"));
    const auto start = u8(compilationDirectory.empty() ? workspace : compilationDirectory);
    dialog.directory(start.c_str());
    const int selected = dialog.show();
    if (selected < 0) error(tr("Open failed"), dialog.errmsg());
    if (selected != 0) return;
    auto directory = fromU8(dialog.filename());
    std::error_code ec;
    if (!fs::is_regular_file(directory / "compile_commands.json", ec))
      error(tr("Compilation Database"), tr("The directory does not contain compile_commands.json."));
    else
      configureAnalysis(std::move(directory));
  }
}

void App::chooseWorkspace() {
  if (treeOperation) return;
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
  fc.title(tr("Open Workspace"));
  std::string dir = u8(workspace);
  fc.directory(dir.c_str());
  int r = fc.show();
  if (r < 0) error(tr("Open failed"), fc.errmsg());
  if (r != 0) return;
  fs::path p = fromU8(fc.filename());
  std::error_code ec;
  if (!fs::is_directory(p, ec)) { error(tr("Cannot open workspace"), u8(p)); return; }
  if (closeAll()) setWorkspace(p);
}

