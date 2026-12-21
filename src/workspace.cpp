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
  if (ec) tree->add(item, ("(unreadable: " + ec.message() + ")").c_str());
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
    error("Cannot open workspace", u8(p) + "\nNot an accessible directory");
    return false;
  }
  workspace = abs;
  loadTree({});
  updateStatus();
  return true;
}

void App::chooseWorkspace() {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
  fc.title("Open Workspace");
  std::string dir = u8(workspace);
  fc.directory(dir.c_str());
  int r = fc.show();
  if (r < 0) error("Open failed", fc.errmsg());
  if (r != 0) return;
  fs::path p = fromU8(fc.filename());
  std::error_code ec;
  if (!fs::is_directory(p, ec)) { error("Cannot open workspace", u8(p)); return; }
  if (closeAll()) setWorkspace(p);
}

