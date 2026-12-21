#include "process_tree.hpp"

#include <windows.h>

ProcessTree::~ProcessTree() {
  if (job) CloseHandle(job);
}

bool ProcessTree::attach(uv_process_t &process) {
  job = CreateJobObjectW(nullptr, nullptr);
  if (!job) return false;
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) &&
         AssignProcessToJobObject(job, process.process_handle);
}

void ProcessTree::terminate(bool) {
  if (job) TerminateJobObject(job, 1);
}
