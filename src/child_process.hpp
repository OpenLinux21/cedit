#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "file_io.hpp"

// Operate from one thread. poll() advances I/O without blocking.
class ChildProcess {
public:
  ChildProcess();
  ~ChildProcess();
  bool start(const std::vector<std::string> &args, const fs::path &directory);
  bool send(std::string message);
  std::string poll();
  bool running() const;

private:
  struct State;
  std::unique_ptr<State> state;
};
