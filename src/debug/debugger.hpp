#pragma once

#include "project.hpp"

#include <memory>

namespace debug {

enum class Status { Idle, Starting, Running, Paused, Stopping, Exited, Failed };
enum class Control { Continue, Pause, StepOver, StepInto, StepOut, Stop };

struct Breakpoint {
  project::Location requested;
  project::Location resolved;
  std::string number;
};

// Keep source breakpoints aligned with a text edit. The first affected line is
// one-based; edits starting at its beginning follow the surviving text.
void moveBreakpointsForEdit(std::vector<project::Location> &points, const fs::path &file,
                            int firstLine, int removedLines, int insertedLines, bool atLineStart);

struct Frame {
  project::Location source;
  std::string function;
};

struct Event {
  enum class Kind { State, Output, Snapshot, Breakpoints };
  Kind kind;
  Status status = Status::Idle;
  std::string text;
  project::Location location;
  std::vector<Frame> stack;
  std::vector<std::pair<std::string, std::string>> locals;
  std::vector<Breakpoint> breakpoints;
};

// UI-thread interface. GDB/MI and the inferior terminal are owned by the worker.
class Debugger {
public:
  Debugger();
  ~Debugger();
  void start(project::Launch launch, std::vector<project::Location> breakpoints);
  void control(Control control);
  void breakpoints(std::vector<project::Location> desired);
  void send(std::string input);
  std::vector<Event> take();
  void stop();

private:
  struct State;
  std::unique_ptr<State> state;
};
} // namespace debug
