#include "process_tree.hpp"

#include <csignal>
#include <unistd.h>

ProcessTree::~ProcessTree() = default;

bool ProcessTree::attach(uv_process_t &process) {
  group = process.pid; // UV_PROCESS_DETACHED starts a new session and process group.
  return group > 0;
}

void ProcessTree::terminate(bool force) {
  if (group > 0) kill(-group, force ? SIGKILL : SIGTERM);
}
