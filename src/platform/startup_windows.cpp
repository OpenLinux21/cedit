#include "startup.hpp"

#include <windows.h>
#include <shellapi.h>

fs::path initialPath(int, char **) {
  int argc = 0;
  auto *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return {};
  const auto path = argc > 1 ? fs::path(argv[1]) : fs::path{};
  LocalFree(argv);
  return path;
}
