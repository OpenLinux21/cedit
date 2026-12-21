#include "app.hpp"

#include <FL/Fl_Menu_Button.H>

namespace {
using workspace_files::Action;
using workspace_files::relativeTo;

struct NewEntry {
  Cmd command;
  const char *extension;
};

constexpr NewEntry newEntries[]{
    {CMD_TREE_NEW_FILE, ""}, {CMD_TREE_NEW_DIRECTORY, ""},
    {CMD_TREE_NEW_C, ".c"}, {CMD_TREE_NEW_CPP, ".cpp"},
    {CMD_TREE_NEW_H, ".h"}, {CMD_TREE_NEW_HPP, ".hpp"},
};

const char *actionTitle(Action action) {
  switch (action) {
    case Action::File: case Action::Directory: return tr("Create Workspace Entry");
    case Action::Move: return tr("Move or Rename Workspace Entry");
    case Action::Copy: return tr("Copy Workspace Entry");
    case Action::Delete: return tr("Delete Workspace Entry");
    case Action::Reveal: return tr("Show in File Manager");
  }
  return "";
}

fs::path selectedPath(const App &app) {
  const auto item = app.nodes.find(app.body->tree->first_selected_item());
  return item == app.nodes.end() ? fs::path{} : item->second.path;
}

fs::path remapped(const fs::path &path, const fs::path &from, const fs::path &to) {
  const auto suffix = relativeTo(path, from);
  if (suffix.empty()) return {};
  return suffix == "." ? to : to / suffix;
}
}

bool App::fileTreeCommandAvailable(Cmd command) {
  if (workspace.empty() || treeOperation || treePrompt) return false;
  const auto path = selectedPath(*this);
  switch (command) {
    case CMD_TREE_RENAME: case CMD_TREE_DELETE: case CMD_TREE_COPY: case CMD_TREE_CUT:
      return !path.empty() && path != workspace;
    case CMD_TREE_PASTE: return !treeClipboard.empty();
    case CMD_TREE_TERMINAL: return !path.empty();
    default: return true;
  }
}

void App::treeMenu(Fl_Tree_Item *item, bool pointer, bool newOnly) {
  if (workspace.empty() || treePrompt) return;
  auto *tree = body->tree;
  if (!newOnly) {
    if (!nodes.count(item)) item = nullptr;
    if (item) tree->select_only(item, 0);
    else tree->deselect_all(nullptr, 0);
    tree->set_item_focus(item);
    tree->redraw();
  }

  auto *group = Fl_Group::current();
  Fl_Group::current(nullptr);
  Fl_Menu_Button popup(0, 0, 0, 0);
  Fl_Group::current(group);
  popup.color(body->treeTitle->color());
  popup.textcolor(body->treeTitle->labelcolor());
  popup.selection_color(tree->selection_color());
  const auto add = [&](Cmd command, bool submenu = false) {
    for (const auto &spec : commandSpecs()) {
      if (spec.command != command) continue;
      auto label = commandLabel(spec);
      if (submenu) label = std::string(tr("New")) + "/" + label;
      auto shortcut = bindings.shortcut(command);
      if (!shortcut && command == CMD_TREE_COPY) shortcut = bindings.shortcut(CMD_COPY);
      if (!shortcut && command == CMD_TREE_CUT) shortcut = bindings.shortcut(CMD_CUT);
      if (!shortcut && command == CMD_TREE_PASTE) shortcut = bindings.shortcut(CMD_PASTE);
      popup.add(label.c_str(), shortcut, nullptr, reinterpret_cast<void *>(static_cast<intptr_t>(command)),
                fileTreeCommandAvailable(command) ? 0 : FL_MENU_INACTIVE);
      break;
    }
  };
  for (const auto &entry : newEntries) add(entry.command, !newOnly);
  if (!newOnly) {
    if (item && item != tree->root()) {
      for (Cmd command : {CMD_TREE_RENAME, CMD_TREE_DELETE, CMD_TREE_CUT, CMD_TREE_COPY}) add(command);
    }
    for (Cmd command : {CMD_TREE_PASTE, CMD_TREE_ABSOLUTE, CMD_TREE_RELATIVE, CMD_TREE_REVEAL,
                        CMD_TREE_TERMINAL}) add(command);
  }
  int x = tree->x() + 8, y = tree->y() + 8;
  if (newOnly) {
    x = body->treeNew->x();
    y = body->treeNew->y() + body->treeNew->h();
  } else if (pointer) {
    x = Fl::event_x();
    y = Fl::event_y();
  } else if (item && item->label_y() >= tree->y() && item->label_y() < tree->y() + tree->h()) {
    x = item->label_x();
    y = item->label_y() + item->label_h();
  }
  treePrompt = true;
  const auto *picked = popup.menu()->pulldown(x, y, 0, 0, nullptr, &popup);
  treePrompt = false;
  if (picked) command(static_cast<Cmd>(reinterpret_cast<intptr_t>(picked->user_data())));
}

void App::fileTreeCommand(Cmd command) {
  auto *selected = body->tree->first_selected_item();
  if (command == CMD_TREE_NEW_MENU) {
    treeMenu(selected, false, true);
    return;
  }
  const auto node = nodes.find(selected);
  const auto path = node == nodes.end() ? workspace : node->second.path;
  const auto directory = node == nodes.end() || node->second.dir ? path : path.parent_path();
  if (command == CMD_TREE_TERMINAL) {
    openTerminal(directory);
    return;
  }
  if (command == CMD_TREE_COPY || command == CMD_TREE_CUT) {
    treeClipboard = path;
    treeCut = command == CMD_TREE_CUT;
    return;
  }
  if (command == CMD_TREE_ABSOLUTE || command == CMD_TREE_RELATIVE) {
    const auto text = u8(command == CMD_TREE_ABSOLUTE ? path : relativeTo(path, workspace));
    Fl::copy(text.data(), static_cast<int>(text.size()), 1);
    return;
  }

  Action action = Action::Reveal;
  fs::path source = path, target;
  if (command == CMD_TREE_PASTE) {
    source = treeClipboard;
    target = directory / source.filename();
    if (source == target && treeCut) return;
    action = treeCut ? Action::Move : Action::Copy;
  } else if (command == CMD_TREE_DELETE) {
    action = Action::Delete;
    const bool modified = std::any_of(docs.begin(), docs.end(), [&](const auto &doc) {
      return doc->modified && !relativeTo(doc->path, path).empty();
    });
    const auto question = modified
        ? message("Permanently delete {0}?\nModified tabs will be kept as unsaved files.", {u8(path)})
        : message("Permanently delete {0}?", {u8(path)});
    treePrompt = true;
    fl_message_title(actionTitle(action));
    const auto confirmed = fl_choice_n("%s", tr("Delete"), tr("Cancel"), nullptr, escLabel(question).c_str());
    treePrompt = false;
    if (confirmed != 0) return;
  } else if (command != CMD_TREE_REVEAL) {
    const bool rename = command == CMD_TREE_RENAME;
    const bool folder = command == CMD_TREE_NEW_DIRECTORY;
    action = rename ? Action::Move : folder ? Action::Directory : Action::File;
    auto name = rename ? u8(path.filename()) : std::string{};
    const auto parent = rename ? path.parent_path() : directory;
    const auto prompt = rename ? message("New name for {0}:", {u8(path.filename())})
        : message("Name in {0}:", {u8(parent)});
    treePrompt = true;
    for (;;) {
      fl_message_title(rename ? tr("Rename Workspace Entry") : actionTitle(action));
      const auto *input = fl_input("%s", name.c_str(), escLabel(prompt).c_str());
      if (!input) break;
      name = input;
      if (workspace_files::validName(name)) {
        for (const auto &entry : newEntries) {
          if (entry.command != command || !*entry.extension) continue;
          const std::string_view extension(entry.extension);
          if (name.size() < extension.size() ||
              name.compare(name.size() - extension.size(), extension.size(), extension) != 0)
            name += extension;
        }
        target = parent / fromU8(name);
        break;
      }
      error(tr("Invalid Name"), tr("Enter a valid single file or directory name."));
    }
    treePrompt = false;
    if (target.empty() || (rename && source == target)) return;
  }

  // Avoid assigning a second Session to a path already used by an open buffer
  // (for example if its file was removed from outside the application).
  if (!target.empty()) {
    for (const auto &doc : docs) {
      if (relativeTo(doc->path, target).empty()) continue;
      if (action == Action::Move && !relativeTo(doc->path, source).empty()) continue;
      error(actionTitle(action), message("{0} is already open in an editor tab.", {u8(doc->path)}));
      return;
    }
  }
  treeOperation = TreeOperation{action, source, target,
      std::async(std::launch::async, [action, source, target] {
        return workspace_files::perform(action, source, target);
      })};
  body->treeNew->deactivate();
}

void App::finishTreeOperation() {
  if (!treeOperation || treeOperation->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return;
  auto operation = std::move(*treeOperation);
  treeOperation.reset();
  body->treeNew->activate();
  auto &[action, source, target, future] = operation;
  workspace_files::Result result;
  try {
    result = future.get();
  } catch (const std::exception &exception) {
    refreshTree(source.parent_path());
    if (!target.empty()) refreshTree(target.parent_path());
    error(actionTitle(action), exception.what());
    return;
  }

  if (!result.movedTo.empty()) {
    const auto &actual = result.movedTo;
    moveTreeItem(source, actual);
    moveOpenDocuments(source, actual);
    if (treeCut && treeClipboard == source &&
        source.parent_path() != target.parent_path() && !result.error) {
      treeClipboard.clear();
      treeCut = false;
    } else if (auto clipboard = remapped(treeClipboard, source, actual); !clipboard.empty()) {
      treeClipboard = std::move(clipboard);
    }
  }
  if (action == Action::Delete) {
    // Even on error, some children may already have been deleted.
    reconcileDeletedDocuments(source);
    if (!result.error && !relativeTo(treeClipboard, source).empty()) treeClipboard.clear();
  }
  if (action == Action::Move || action == Action::Delete) refreshTree(source.parent_path());
  if (!target.empty()) refreshTree(target.parent_path());
  if (action == Action::File && !result.error) openFile(target);
  if (!result.error && !result.cleanupError) return;

  std::string details;
  if (result.error == std::errc::file_exists)
    details = tr("An entry with that name already exists.");
  else if (result.error == std::errc::cross_device_link)
    details = tr("This entry cannot be moved across file systems.");
  else if (result.error)
    details = result.error.message();
  if (result.cleanupError)
    details += message("\nRecovery path: {0}\n{1}", {u8(result.recoveryPath), result.cleanupError.message()});
  error(actionTitle(action), u8(target.empty() ? source : target) + "\n" + details);
}
