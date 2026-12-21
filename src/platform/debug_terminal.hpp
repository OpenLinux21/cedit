#pragma once

#include <string>

class DebugTerminal {
public:
  DebugTerminal();
  ~DebugTerminal();
  DebugTerminal(const DebugTerminal &) = delete;
  DebugTerminal &operator=(const DebugTerminal &) = delete;
  const std::string &name() const { return slaveName; }
  std::string poll();
  void send(std::string input);
  void terminateInferior(int pid);

private:
  int master = -1, slave = -1;
  std::string slaveName, pending;
};
