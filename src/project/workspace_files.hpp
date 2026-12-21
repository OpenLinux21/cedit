#pragma once

#include "file_io.hpp"

#include <map>
#include <memory>
#include <vector>

namespace workspace_files {

struct Entry {
  fs::path path;
  std::string name, sortKey;
  bool directory;
};

struct Listing {
  std::vector<Entry> entries;
  std::error_code error;
};

class Monitor {
public:
  Monitor();
  ~Monitor();
  void refresh(const fs::path &directory);
  void forget(const fs::path &directory);
  std::map<fs::path, Listing> take();

private:
  struct State;
  std::unique_ptr<State> state;
};

bool validName(const std::string &name);
// An empty result means path is neither the given entry nor a descendant.
fs::path relativeTo(const fs::path &path, const fs::path &entry);

enum class Action { File, Directory, Move, Copy, Delete, Reveal };
struct Result {
  std::error_code error, cleanupError;
  fs::path recoveryPath;
  fs::path movedTo;
};

Result perform(Action action, const fs::path &source, const fs::path &target = {});

}
