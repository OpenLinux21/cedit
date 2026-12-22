#include "app.hpp"
#include "startup.hpp"

int main(int argc, char **argv) {
  const auto arg = initialPath(argc, argv);

  Fl::scheme("base");
  Fl::background(229, 232, 237);
  Fl::background2(248, 248, 246);
  Fl::foreground(42, 49, 59);
  Fl::set_color(FL_SELECTION_COLOR, 205, 221, 240);
  Fl::keyboard_screen_scaling(0); // Ctrl +/-/0 change the font size, not the GUI scale
  Fl::lock(); // enable multithreading support (Fl::awake)

  static App app;
  App::instance = &app;
  app.build();

  std::error_code ec;
  const auto cwd = fs::current_path(ec);
  fs::path start = cwd, file;
  if (!arg.empty()) {
    start = fs::absolute(arg, ec);
    if (fs::is_regular_file(start, ec)) {
      file = start;
      start = file.parent_path();
    }
  } else if (app.settings.workspace.is_absolute() && fs::is_directory(app.settings.workspace, ec)) {
    start = app.settings.workspace;
  }
  app.win->show();
  if (!app.setWorkspace(start) && !app.setWorkspace(cwd)) return 1;
  app.restoreTabs();
  if (!file.empty()) app.openFile(file);
  if (!app.bindings.issues().empty()) App::error(tr("Shortcut settings"), app.bindings.issues());

  int rc = Fl::run();
  if (app.cancelQuickIndex) *app.cancelQuickIndex = true;
  if (app.cancelTextSearch) *app.cancelTextSearch = true;
  app.shutdownTerminal();
  Fl::remove_timeout(App::projectTimer, &app);
  Fl::remove_timeout(App::treeTimer, &app);
  app.treeMonitor.reset();
  app.projectJobs.stop();
  app.debugger.stop();
  app.analysis.stop();
  delete app.findWin;
  delete app.win;
  return rc;
}
