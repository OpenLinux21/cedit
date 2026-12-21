#include "debug_terminal.hpp"

#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

DebugTerminal::DebugTerminal() {
  master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) return;
  const auto *name = ptsname(master);
  if (!name) return;
  slave = open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (slave < 0) return;
  termios settings{};
  if (tcgetattr(slave, &settings) == 0) {
    settings.c_lflag &= ~ECHO;
    tcsetattr(slave, TCSANOW, &settings);
  }
  slaveName = name;
}

DebugTerminal::~DebugTerminal() {
  if (slave >= 0) close(slave);
  if (master >= 0) close(master);
}

std::string DebugTerminal::poll() {
  if (master < 0) return {};
  if (!pending.empty()) {
    const auto count = write(master, pending.data(), pending.size());
    if (count > 0) pending.erase(0, static_cast<size_t>(count));
  }
  char buffer[8192];
  const auto count = read(master, buffer, sizeof buffer);
  return count > 0 ? std::string(buffer, static_cast<size_t>(count)) : std::string{};
}

void DebugTerminal::send(std::string input) {
  if (pending.size() + input.size() <= 65536) pending += input;
}

void DebugTerminal::terminateInferior(int pid) {
  if (pid > 0) kill(pid, SIGKILL);
}
