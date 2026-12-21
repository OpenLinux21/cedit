#include "app.hpp"

void App::forgetChildren(Fl_Tree_Item *it) {
  for (int i = 0; i < it->children(); ++i) {
    forgetChildren(it->child(i));
    nodes.erase(it->child(i));
  }
}

void App::populate(Fl_Tree_Item *item) {
  Node &node = nodes[item];
  Fl_Tree *tree = body->tree;
  forgetChildren(item);
  tree->clear_children(item);
  node.loaded = true;
  struct E { std::string name, key; fs::path path; bool dir; };
  std::vector<E> entries;
  std::error_code ec;
  fs::directory_iterator it(node.path, fs::directory_options::skip_permission_denied, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    std::string name = u8(it->path().filename());
    entries.push_back({name, lowerAscii(name), it->path(), it->is_directory(e2)});
  }
  if (ec) tree->add(item, message("(unreadable: {0})", {ec.message()}).c_str());
  std::sort(entries.begin(), entries.end(), [](const E &a, const E &b) {
    if (a.dir != b.dir) return a.dir;
    if (a.key != b.key) return a.key < b.key;
    return a.name < b.name;
  });
  for (const E &e : entries) {
    Fl_Tree_Item *child = tree->add(item, e.name.c_str());
    nodes[child] = {e.path, e.dir, false};
    if (e.dir) {
      tree->add(child, "..."); // placeholder; read when expanded
      tree->close(child, 0);
    }
  }
  tree->redraw();
}

void App::collectOpen(Fl_Tree_Item *it, std::set<std::string> &open) {
  auto n = nodes.find(it);
  if (n != nodes.end() && n->second.dir && it->is_open()) open.insert(u8(n->second.path));
  for (int i = 0; i < it->children(); ++i) collectOpen(it->child(i), open);
}

void App::restoreOpen(Fl_Tree_Item *it, const std::set<std::string> &open) {
  for (int i = 0; i < it->children(); ++i) {
    Fl_Tree_Item *c = it->child(i);
    auto n = nodes.find(c);
    if (n != nodes.end() && n->second.dir && open.count(u8(n->second.path))) {
      populate(c);
      body->tree->open(c, 0);
      restoreOpen(c, open);
    }
  }
}

void App::loadTree(const std::set<std::string> &open) {
  Fl_Tree *tree = body->tree;
  tree->clear();
  nodes.clear();
  std::string name = u8(workspace.filename());
  if (name.empty()) name = u8(workspace);
  Fl_Tree_Item *root = tree->add("root");
  tree->root_label(name.c_str());
  // use the real root node for the workspace
  tree->remove(root);
  root = tree->root();
  nodes[root] = {workspace, true, false};
  populate(root);
  restoreOpen(root, open);
  tree->redraw();
}

void App::refreshTree() {
  std::set<std::string> open;
  if (body->tree->root()) collectOpen(body->tree->root(), open);
  int scroll = body->tree->vposition();
  loadTree(open);
  body->tree->vposition(scroll);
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
      if (n != nodes.end() && !n->second.loaded) populate(item);
      break;
    }
    case FL_TREE_REASON_SELECTED:
    case FL_TREE_REASON_RESELECTED:
      if (Fl::event() != FL_KEYBOARD) activate(item, true);
      break;
    default: break;
  }
}

bool App::setWorkspace(const fs::path &p) {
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
  projectModel.reset();
  inspectProject();
  configureAnalysis(workspace == settings.workspace ? settings.compilationDirectory : fs::path{});
  loadTree({});
  updateStatus();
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

