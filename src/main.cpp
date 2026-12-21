#include "app.hpp"

int main(int argc, char **argv) {
  std::string arg;
#ifdef _WIN32
  (void)argc;
  (void)argv;
  int wargc = 0;
  if (LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
    if (wargc > 1) arg = narrow(wargv[1]);
    LocalFree(wargv);
  }
  _wputenv(L"LC_MESSAGES=C"); // inherited by child processes: fixed diagnostic language
  _wputenv(L"LANGUAGE=en");
#else
  if (argc > 1) arg = argv[1];
  signal(SIGPIPE, SIG_IGN);
#endif

  Fl::scheme("base");
  Fl::background(232, 232, 232);
  Fl::background2(255, 255, 255);
  Fl::foreground(16, 16, 16);
  Fl::set_color(FL_SELECTION_COLOR, 30, 80, 150);
  Fl::keyboard_screen_scaling(0); // Ctrl +/-/0 change the font size, not the GUI scale
  Fl::lock(); // enable multithreading support (Fl::awake)

  static App app;
  App::instance = &app;
  app.build();

  std::error_code ec;
  fs::path start = arg.empty() ? fs::current_path(ec) : fromU8(arg);
  app.win->show();
  if (!app.setWorkspace(start)) app.setWorkspace(fs::current_path(ec));
  app.checker.start(App::resultsReady);

  int rc = Fl::run();
  app.checker.stop();
  return rc;
}
