#include "startup.hpp"

#include <csignal>

fs::path initialPath(int argc, char **argv) {
  std::signal(SIGPIPE, SIG_IGN);
  return argc > 1 ? fromU8(argv[1]) : fs::path{};
}
