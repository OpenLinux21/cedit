#include "app.hpp"
#include "icons.hpp"

void MainMenu::clearIcons() {
  for (const auto &[index, label] : labels)
    const_cast<Fl_Menu_Item &>(menu()[index]).label(FL_NORMAL_LABEL, label.labelb);
  labels.clear();
}

void MainMenu::addIcons() {
  menu_end();
  for (int i = 0; i < size(); ++i) {
    auto &item = const_cast<Fl_Menu_Item &>(menu()[i]);
    if (!item.label() || !item.callback()) continue;
    const auto command = static_cast<Cmd>(reinterpret_cast<intptr_t>(item.user_data()));
    if (const auto id = commandIcon(command)) {
      if (auto *image = icon(*id)) {
        auto &label = labels[i];
        label = {reinterpret_cast<const char *>(image), item.label(), FL_IMAGE_LABEL, FL_NORMAL_LABEL};
        label.label(&item);
      }
    }
  }
}

void App::buildToolbar() {
  toolbar = new Fl_Group(0, MENU_H, 1200, TOOLBAR_H);
  toolbar->box(FL_FLAT_BOX);
  int x = PAD;
  constexpr Cmd actions[] = {CMD_NEW, CMD_OPEN, CMD_SAVE, CMD_FIND, CMD_QUICK_OPEN,
                             CMD_SELECT_BUILD_CONFIGURATION, CMD_BUILD_TARGET, CMD_BUILD,
                             CMD_BUILD_RUN, CMD_DEBUG_START, CMD_CANCEL_BUILD};
  for (const auto action : actions) {
    const bool choice = action == CMD_SELECT_BUILD_CONFIGURATION || action == CMD_BUILD_TARGET;
    const int width = choice ? 136 : 30;
    auto *button = new Fl_Button(x, MENU_H + 2, width, TOOLBAR_H - 4);
    button->box(FL_THIN_UP_BOX);
    button->image(icon(*commandIcon(action)));
    button->deimage(icon(*commandIcon(action), 16, true));
    if (choice) {
      button->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_CLIP | FL_ALIGN_IMAGE_NEXT_TO_TEXT);
    }
    button->callback(menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(action)));
    toolButtons.emplace(action, button);
    x += width + 2;
    if (action == CMD_QUICK_OPEN || action == CMD_BUILD_TARGET) x += PAD;
  }
  toolbar->resizable(nullptr);
  toolbar->end();
}

void App::updateToolbar() {
  const auto saved = settings.projects.find(u8(workspace));
  const std::string configuration = saved == settings.projects.end() ? "Debug" : saved->second.configuration;
  std::string target;
  if (saved != settings.projects.end()) {
    const auto profile = saved->second.builds.find(configuration);
    if (profile != saved->second.builds.end()) target = profile->second.target;
  }
  for (const auto &spec : commandSpecs()) {
    const auto found = toolButtons.find(spec.command);
    if (found == toolButtons.end()) continue;
    auto *button = found->second;
    const auto key = bindings.shortcut(spec.command);
    auto tip = commandLabel(spec);
    if (key) tip += " (" + std::string(fl_shortcut_label(key)) + ')';
    const char *label = nullptr;
    if (spec.command == CMD_SELECT_BUILD_CONFIGURATION) label = configuration.c_str();
    if (spec.command == CMD_BUILD_TARGET) label = target.empty() ? tr("Default target") : target.c_str();
    if (label) {
      tip += "\n";
      tip += label;
      if (!button->label() || std::string_view(button->label()) != label) button->copy_label(label);
    }
    if (!button->tooltip() || std::string_view(button->tooltip()) != tip) button->copy_tooltip(tip.c_str());
    const bool enabled = commandAvailable(spec.command);
    if (enabled != static_cast<bool>(button->active())) {
      if (enabled) button->activate();
      else button->deactivate();
    }
  }
}
