#pragma once

#include <uv.h>

class ProcessTree {
public:
  ~ProcessTree();
  bool attach(uv_process_t &process);
  void terminate(bool force);

private:
#ifdef _WIN32
  void *job = nullptr;
#else
  uv_pid_t group = 0;
#endif
};
