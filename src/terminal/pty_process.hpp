#pragma once

#include "terminal_settings.hpp"

#include <filesystem>
#include <functional>
#include <string_view>
#include <sys/types.h>

namespace terminal {

struct TerminalSize {
  int rows = 24, columns = 80, width = 0, height = 0;
  bool operator==(const TerminalSize &) const = default;
};

std::filesystem::path userHome();
std::vector<std::string> availableShells();

class PtyProcess {
public:
  using Output = std::function<void(std::string_view)>;
  using Exit = std::function<void(int)>;

  PtyProcess() = default;
  ~PtyProcess();
  PtyProcess(const PtyProcess &) = delete;
  PtyProcess &operator=(const PtyProcess &) = delete;

  // Use on the FLTK thread; destruction of an active process is for final shutdown.
  std::string start(const TerminalSettings &settings, const std::filesystem::path &directory,
                    TerminalSize size, Output output, Exit exit);
  bool send(std::string_view bytes);
  void resize(TerminalSize size);
  void stop();
  bool finished() const { return pid < 0; }

private:
  static void ready(int, void *);
  static void childReady(int, void *);
  static void checkChild(void *);
  static void finishStop(void *);
  void readOutput();
  void writeInput();
  void observeExit();
  void detach();
  void hangup();
  void reap();

  int master = -1, pidfd = -1;
  pid_t pid = -1;
  bool writing = false, eof = false, exited = false;
  std::string pending;
  Output output;
  Exit exit;
};

} // namespace terminal
