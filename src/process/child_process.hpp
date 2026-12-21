#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "file_io.hpp"

// Operate from one thread. poll() advances I/O without blocking.
class ChildProcess {
public:
  struct Options {
    bool captureErrors = false;
    bool processTree = false;
    std::map<std::string, std::string> environment;
  };
  struct Exit { std::int64_t code; int signal; };

  ChildProcess();
  ~ChildProcess();
  bool start(const std::vector<std::string> &args, const fs::path &directory);
  bool start(const std::vector<std::string> &args, const fs::path &directory,
             const Options &options);
  bool send(std::string message);
  std::string poll();
  std::string takeErrors();
  bool running() const;
  bool finished() const;
  std::optional<Exit> exit() const;
  std::string error() const;
  void terminate(bool force);

private:
  struct State;
  std::unique_ptr<State> state;
};
