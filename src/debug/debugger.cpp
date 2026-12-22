#include "debugger.hpp"
#include "child_process.hpp"
#include "mi.hpp"

#ifdef CEDIT_DEBUG_TERMINAL
#include "debug_terminal.hpp"
#endif

#include <charconv>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace debug {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Debugger::State {
  struct Start { project::Launch launch; std::vector<project::Location> breakpoints; };
  std::mutex mutex;
  std::condition_variable changed;
  bool closing = false, stopRequested = false;
  std::optional<Start> next;
  std::optional<std::vector<project::Location>> desired;
  std::deque<Control> controls;
  std::string input;
  std::vector<Event> events;
  std::thread worker;

  State() : worker([this] { work(); }) {}

  void post(Event event) {
    std::lock_guard lock(mutex);
    if (events.size() == 4096) events.erase(events.begin(), events.begin() + 1024);
    events.push_back(std::move(event));
  }

  bool stopping() {
    std::lock_guard lock(mutex);
    return closing || stopRequested;
  }

  void work();
};

#ifdef CEDIT_DEBUG_TERMINAL
namespace {
int number(std::string_view text) {
  int value = 0;
  std::from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

project::Location location(const mi::Value &value) {
  const auto &path = value["fullname"].text;
  return {path.empty() ? fs::path{} : fromU8(path), number(value["line"].text), 1};
}

using Key = std::pair<fs::path, int>;
Key key(const project::Location &source) { return {source.file.lexically_normal(), source.line}; }

const char *commandFor(Control control) {
  switch (control) {
    case Control::Continue: return "-exec-continue";
    case Control::Pause: return "-exec-interrupt";
    case Control::StepOver: return "-exec-next";
    case Control::StepInto: return "-exec-step";
    case Control::StepOut: return "-exec-finish";
    case Control::Stop: return nullptr;
  }
  return nullptr;
}

class Session {
public:
  Session(const project::Launch &launch, std::function<void(Event)> notify,
          std::function<bool()> stop)
      : launch(launch), notify(std::move(notify)), stop(std::move(stop)) {}

  ~Session() {
    if (inferiorPid > 0) terminal.terminateInferior(inferiorPid);
  }

  bool start(const std::vector<project::Location> &desired) {
    change(Status::Starting);
    if (terminal.name().empty()) return fail("Cannot open a terminal for the debugged program.");
    if (!process.start({u8(launch.debugger), "--nx", "--quiet", "--interpreter=mi2",
                        "-iex", "set auto-load off"},
                       launch.directory, {true, true, {{"DEBUGINFOD_URLS", ""}}}))
      return fail(process.error());
    if (!ok("-gdb-set confirm off") || !ok("-gdb-set pagination off") ||
        !ok("-gdb-set mi-async on") || !ok("-gdb-set startup-with-shell off") ||
        !ok("-gdb-set disable-randomization off") ||
        !ok("-gdb-set print elements 100") ||
        !ok("-file-exec-and-symbols " + mi::quote(u8(launch.program))) ||
        !ok("-inferior-tty-set " + mi::quote(terminal.name())))
      return fail("GDB could not initialize the debugging session.");
    std::string args = "-exec-arguments";
    for (const auto &arg : launch.arguments) args += " " + mi::quote(arg);
    if (!ok(args)) return fail("GDB rejected the run arguments.");
    for (const auto &[name, value] : launch.environment) {
      if (name.empty() || name.find_first_of(" \t\r\n=") != name.npos ||
          value.find_first_of("\r\n") != value.npos ||
          !ok("-interpreter-exec console " + mi::quote("set environment " + name + "=" + value)))
        return fail("GDB rejected a run environment variable.");
    }

    sync(desired);
    if (!ok("-exec-run")) return fail("GDB could not start the program.");
    return true;
  }

  bool active() const { return status != Status::Exited && status != Status::Failed; }

  void control(Control control) {
    if ((control == Control::Pause && status == Status::Running) ||
        (control != Control::Pause && status == Status::Paused)) {
      if (auto command = commandFor(control)) ok(command);
    }
  }

  void send(std::string input) { terminal.send(std::move(input)); }

  void sync(const std::vector<project::Location> &desired) {
    std::map<Key, project::Location> wanted;
    for (const auto &source : desired)
      if (source) wanted.emplace(key(source), source);
    for (auto item = installed.begin(); item != installed.end();) {
      if (!wanted.count(item->first) && ok("-break-delete " + item->second.number))
        item = installed.erase(item);
      else
        ++item;
    }
    for (const auto &[id, source] : wanted) {
      if (installed.count(id) || stop()) continue;
      const auto response = issue("-break-insert -f --source " + mi::quote(u8(source.file)) +
                                  " --line " + std::to_string(source.line));
      if (!response || response->name != "done") continue;
      const auto &record = response->payload["bkpt"];
      const auto &idText = record["number"].text;
      if (!idText.empty()) installed.emplace(id, Breakpoint{source, location(record), idText});
    }
    publishBreakpoints();
  }

  void poll() {
    pump();
    if (!process.running() && active()) {
      fail("GDB exited unexpectedly.");
      return;
    }
    if (!snapshotPending || status != Status::Paused) return;
    snapshotPending = false;
    Event event{Event::Kind::Snapshot};
    event.status = status;
    event.location = pausedAt;
    if (const auto frames = issue("-stack-list-frames 0 31"))
      for (const auto &[name, frame] : frames->payload["stack"].children)
        event.stack.push_back({location(frame), frame["func"].text});
    if (const auto locals = issue("-stack-list-variables --all-values"))
      for (const auto &[name, variable] : locals->payload["variables"].children)
        event.locals.emplace_back(variable["name"].text, variable["value"].text);
    if (status == Status::Paused) notify(std::move(event));
  }

  void finish(bool requested) {
    if (requested) change(Status::Stopping);
    if (process.running()) issue("-gdb-exit", true);
    const auto deadline = Clock::now() + 500ms;
    while (process.running() && Clock::now() < deadline) {
      pump();
      std::this_thread::sleep_for(10ms);
    }
    if (process.running()) process.terminate(true);
    pump();
    if (requested) change(Status::Exited, "Debug session stopped.");
  }

private:
  const project::Launch &launch;
  std::function<void(Event)> notify;
  std::function<bool()> stop;
  ChildProcess process;
  DebugTerminal terminal;
  Status status = Status::Idle;
  std::map<Key, Breakpoint> installed;
  std::string pending;
  unsigned sequence = 0;
  std::optional<mi::Record> response;
  int inferiorPid = 0;
  bool snapshotPending = false;
  project::Location pausedAt;

  void change(Status next, std::string text = {}) {
    if (status == next && text.empty()) return;
    status = next;
    notify({Event::Kind::State, status, std::move(text)});
  }
  bool fail(std::string text) {
    change(Status::Failed, std::move(text));
    return false;
  }
  void output(std::string text) {
    if (!text.empty()) notify({Event::Kind::Output, status, std::move(text)});
  }
  void publishBreakpoints() {
    Event event{Event::Kind::Breakpoints};
    for (const auto &[id, breakpoint] : installed) event.breakpoints.push_back(breakpoint);
    notify(std::move(event));
  }

  void record(mi::Record item) {
    switch (item.kind) {
      case '^':
        if (item.token == sequence) response = std::move(item);
        break;
      case '~': case '@': case '&':
        output(std::move(item.payload.text));
        break;
      case '*':
        if (status == Status::Stopping) break;
        if (item.name == "running") change(Status::Running);
        if (item.name == "stopped") {
          const auto &reason = item.payload["reason"].text;
          if (reason.rfind("exited", 0) == 0) {
            const auto code = item.payload["exit-code"].text;
            if (!code.empty()) output("Exit: " + code + "\n");
            if (reason == "exited-signalled") output(item.payload["signal-name"].text + "\n");
            change(Status::Exited, "Debugged program exited.");
          } else {
            pausedAt = location(item.payload["frame"]);
            snapshotPending = true;
            change(Status::Paused);
          }
        }
        break;
      case '=':
        if (item.name == "thread-group-started") inferiorPid = number(item.payload["pid"].text);
        if (item.name == "thread-group-exited") inferiorPid = 0;
        if (item.name == "breakpoint-modified") {
          const auto &record = item.payload["bkpt"];
          for (auto &[id, breakpoint] : installed)
            if (breakpoint.number == record["number"].text) breakpoint.resolved = location(record);
          publishBreakpoints();
        }
        break;
    }
  }

  void pump() {
    pending += process.poll();
    size_t start = 0;
    size_t end;
    while ((end = pending.find('\n', start)) != pending.npos) {
      if (auto item = mi::parse(std::string_view(pending).substr(start, end - start)))
        record(std::move(*item));
      start = end + 1;
    }
    pending.erase(0, start);
    if (pending.size() > 1024 * 1024) pending.clear();
    output(process.takeErrors());
    for (int i = 0; i < 16; ++i) {
      auto chunk = terminal.poll();
      if (chunk.empty()) break;
      output(std::move(chunk));
    }
  }

  std::optional<mi::Record> issue(const std::string &command, bool exiting = false) {
    response.reset();
    if (!process.send(std::to_string(++sequence) + command + "\n")) return {};
    const auto deadline = Clock::now() + (exiting ? 500ms : 5000ms);
    while (Clock::now() < deadline && (exiting || !stop())) {
      pump();
      if (response) {
        if (response->name == "error") output(response->payload["msg"].text + "\n");
        return std::exchange(response, std::nullopt);
      }
      if (!process.running()) break;
      std::this_thread::sleep_for(10ms);
    }
    return {};
  }
  bool ok(const std::string &command) {
    const auto result = issue(command);
    return result && result->name != "error";
  }
};
} // namespace
#endif

void Debugger::State::work() {
  for (;;) {
    Start request;
    {
      std::unique_lock lock(mutex);
      changed.wait(lock, [&] { return closing || next.has_value(); });
      if (closing) return;
      request = std::move(*next);
      next.reset();
    }
#ifdef CEDIT_DEBUG_TERMINAL
    Session session(request.launch, [this](Event event) { post(std::move(event)); },
                    [this] { return stopping(); });
    if (session.start(request.breakpoints)) {
      while (session.active() && !stopping()) {
        std::optional<std::vector<project::Location>> breakpoints;
        std::deque<Control> actions;
        std::string bytes;
        {
          std::unique_lock lock(mutex);
          changed.wait_for(lock, 20ms, [&] {
            return closing || stopRequested || desired || !controls.empty() || !input.empty();
          });
          breakpoints = std::exchange(desired, {});
          controls.swap(actions);
          bytes.swap(input);
        }
        if (stopping()) break;
        session.send(std::move(bytes));
        session.poll();
        if (breakpoints && session.active()) session.sync(*breakpoints);
        for (auto action : actions) session.control(action);
      }
    }
    session.finish(stopping());
#else
    post({Event::Kind::State, Status::Failed, "GDB program terminals are unavailable on this platform."});
#endif
  }
}

Debugger::Debugger() : state(std::make_unique<State>()) {}
Debugger::~Debugger() { stop(); }

void moveBreakpointsForEdit(std::vector<project::Location> &points, const fs::path &file,
                            int firstLine, int removedLines, int insertedLines, bool atLineStart) {
  if (removedLines == insertedLines) return;
  std::set<int> seen;
  for (auto it = points.begin(); it != points.end();) {
    if (it->file != file || it->line < firstLine) {
      ++it;
      continue;
    }
    if (it->line > firstLine + removedLines) it->line += insertedLines - removedLines;
    else if (it->line != firstLine || atLineStart) it->line = firstLine + insertedLines;
    if (seen.insert(it->line).second) ++it;
    else it = points.erase(it);
  }
}

void Debugger::start(project::Launch launch, std::vector<project::Location> breakpoints) {
  {
    std::lock_guard lock(state->mutex);
    state->next = State::Start{std::move(launch), std::move(breakpoints)};
    state->stopRequested = false;
    state->desired.reset();
    state->controls.clear();
    state->input.clear();
    state->events.clear();
  }
  state->changed.notify_one();
}

void Debugger::control(Control control) {
  {
    std::lock_guard lock(state->mutex);
    if (control == Control::Stop) state->stopRequested = true;
    else if (state->controls.size() < 32) state->controls.push_back(control);
  }
  state->changed.notify_one();
}

void Debugger::breakpoints(std::vector<project::Location> desired) {
  {
    std::lock_guard lock(state->mutex);
    state->desired = std::move(desired);
  }
  state->changed.notify_one();
}

void Debugger::send(std::string input) {
  {
    std::lock_guard lock(state->mutex);
    if (state->input.size() + input.size() <= 65536) state->input += input;
  }
  state->changed.notify_one();
}

std::vector<Event> Debugger::take() {
  std::lock_guard lock(state->mutex);
  return std::exchange(state->events, {});
}

void Debugger::stop() {
  {
    std::lock_guard lock(state->mutex);
    state->closing = true;
  }
  state->changed.notify_one();
  if (state->worker.joinable()) state->worker.join();
}
} // namespace debug
