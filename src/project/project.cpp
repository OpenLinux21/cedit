#include "build_adapter.hpp"
#include "child_process.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <regex>
#include <sstream>
#include <thread>
#include <utility>

namespace project {
using Clock = std::chrono::steady_clock;

bool regular(const fs::path &path) {
  std::error_code error;
  return fs::is_regular_file(path, error);
}

fs::path resolve(const fs::path &directory, const fs::path &path) {
  return path.empty() ? directory : (directory / path).lexically_normal();
}

bool isExecutable(const fs::path &file) {
  std::error_code error;
  const auto status = fs::status(file, error);
  if (!fs::is_regular_file(status)) return false;
#ifdef _WIN32
  return lowerAscii(u8(file.extension())) == ".exe";
#else
  using P = fs::perms;
  return (status.permissions() & (P::owner_exec | P::group_exec | P::others_exec)) != P::none;
#endif
}

namespace {
fs::path findTool(const std::string &name) {
  const char *path = std::getenv("PATH");
  if (!path) return {};
#ifdef _WIN32
  const char separator = ';';
  const auto file = fromU8(name + ".exe");
#else
  const char separator = ':';
  const auto file = fromU8(name);
#endif
  std::istringstream paths(path);
  std::string item;
  while (std::getline(paths, item, separator)) {
    if (item.empty()) continue;
    std::error_code error;
    auto candidate = fs::absolute(fromU8(item) / file, error);
    if (!error && isExecutable(candidate)) return candidate;
  }
  return {};
}

Location sourceLocation(const std::string &line, const fs::path &cwd) {
  if (line.size() > 4096) return {};
  static const std::regex gcc(R"(^(.+?):([0-9]{1,9}):(?:([0-9]{1,9}):)?\s*(?:fatal error|error|warning|note):)");
  static const std::regex msvc(R"(^(.+)\(([0-9]{1,9})(?:,([0-9]{1,9}))?\)\s*:\s*(?:fatal error|error|warning|note)\b)");
  std::smatch match;
  if (!std::regex_search(line, match, gcc) && !std::regex_search(line, match, msvc)) return {};
  return {resolve(cwd, fromU8(match[1])), std::stoi(match[2]),
          match[3].matched ? std::max(1, std::stoi(match[3])) : 1};
}

std::string plainOutput(std::string text) {
  static const std::regex ansi("\x1b\\[[0-?]*[ -/]*[@-~]");
  return std::regex_replace(text, ansi, "");
}
} // namespace

fs::path executable(const Request &request, const Model &model) {
  const auto &run = request.run;
  if (!run.program.empty()) {
    const auto file = resolve(request.root, run.program);
    return isExecutable(file) ? file : fs::path{};
  }
  const auto &selected = run.target.empty() ? request.build.target : run.target;
  fs::path candidate;
  for (const auto &target : model.targets) {
    if (target.type != "EXECUTABLE" || (!selected.empty() && target.name != selected)) continue;
    for (const auto &artifact : target.artifacts) {
      if (!isExecutable(artifact)) continue;
      if (!candidate.empty()) return {}; // ambiguous without a target selection
      candidate = artifact;
    }
  }
  if (candidate.empty() && model.system == System::Make && !selected.empty()) {
    const auto inferred = resolve(resolve(request.root, request.build.directory), fromU8(selected));
    if (isExecutable(inferred)) candidate = inferred;
  }
  return candidate;
}

struct Jobs::State {
  std::mutex mutex;
  std::condition_variable changed;
  bool stopped = false, cancelled = false;
  unsigned long generation = 0;
  std::optional<Request> waiting;
  std::vector<Event> events;
  std::string input;
  std::vector<std::unique_ptr<BuildAdapter>> adapters;
  std::map<std::string, Tool> tools;
  std::thread worker;
  struct Metadata {
    std::shared_ptr<const Model> model;
    BuildAdapter *adapter = nullptr;
  };
  Metadata last;

  State() {
    adapters.push_back(cmakeAdapter());
    adapters.push_back(makeAdapter());
    worker = std::thread([this] { loop(); });
  }

  void post(unsigned long id, Event event) {
    std::lock_guard lock(mutex);
    if (id != generation || stopped) return;
    constexpr size_t limit = 4096;
    if (events.size() == limit) events.erase(events.begin(), events.begin() + limit / 4);
    events.push_back(std::move(event));
  }

  bool interrupted(unsigned long id) {
    std::lock_guard lock(mutex);
    return stopped || cancelled || generation != id;
  }

  Result execute(unsigned long id, const Command &command, bool log, bool acceptsInput,
                 std::chrono::seconds timeout = {}) {
    using namespace std::chrono_literals;
    if (interrupted(id)) return {};
    ChildProcess process;
    if (!process.start(command.arguments, command.directory, {true, true, command.environment})) {
      post(id, {Event::Kind::Output, process.error()});
      return {};
    }

    fs::path cwd = command.directory;
    std::vector<fs::path> directories;
    std::string outLine, errLine;
    Result result;
    const auto started = Clock::now();
    auto cancelAt = Clock::time_point::max();
    bool forced = false;
    auto line = [&](std::string text) {
      text = plainOutput(std::move(text));
      if (!text.empty() && text.back() == '\r') text.pop_back();
      const auto entering = text.find("Entering directory '");
      if (entering != std::string::npos && text.back() == '\'') {
        directories.push_back(cwd);
        const auto start = entering + sizeof("Entering directory '") - 1;
        cwd = resolve(cwd, fromU8(text.substr(start, text.size() - start - 1)));
      } else if (text.find("Leaving directory '") != std::string::npos && !directories.empty()) {
        cwd = directories.back();
        directories.pop_back();
      }
      const auto location = sourceLocation(text, cwd);
      post(id, {Event::Kind::Output, std::move(text), location});
    };
    auto consume = [&](std::string &pending, const std::string &chunk) {
      pending += chunk;
      size_t start = 0;
      size_t next;
      while ((next = pending.find('\n', start)) != std::string::npos) {
        line(pending.substr(start, next - start));
        start = next + 1;
      }
      pending.erase(0, start);
      if (pending.size() > 16384) line(std::exchange(pending, {}));
    };
    for (;;) {
      const auto out = process.poll();
      const auto err = process.takeErrors();
      if (log) {
        consume(outLine, out);
        consume(errLine, err);
        // A prompt without a newline must be visible while the program waits for input.
        if (acceptsInput && !outLine.empty()) line(std::exchange(outLine, {}));
        if (acceptsInput && !errLine.empty()) line(std::exchange(errLine, {}));
      } else {
        if (result.output.size() + out.size() > 64 * 1024 * 1024) {
          process.terminate(true);
          return {};
        }
        result.output += out;
        if (!err.empty()) consume(errLine, err);
      }
      const auto now = Clock::now();
      if (cancelAt == Clock::time_point::max() &&
          (interrupted(id) || (timeout.count() && now - started > timeout))) {
        cancelAt = now;
        process.terminate(false);
      }
      if (process.finished()) break;
      if (!forced && now - 400ms >= cancelAt) {
        forced = true;
        process.terminate(true);
      }
      // Some programs move descendants to separate sessions and leave the pipes open.
      if (forced && now - 2s >= cancelAt) break;
      {
        std::unique_lock lock(mutex);
        if (acceptsInput && generation == id && !input.empty())
          process.send(std::exchange(input, {}));
        changed.wait_for(lock, 20ms);
      }
    }
    if (cancelAt != Clock::time_point::max()) process.terminate(true);
    if (!outLine.empty()) line(std::move(outLine));
    if (!errLine.empty()) line(std::move(errLine));
    const auto exit = process.exit();
    if (exit && !exit->signal) result.code = static_cast<int>(exit->code);
    result.success = result.code == 0 && cancelAt == Clock::time_point::max();
    if (log) {
      if (exit && exit->signal)
        post(id, {Event::Kind::Output, "Signal: " + std::to_string(exit->signal)});
      else if (exit)
        post(id, {Event::Kind::Output, "Exit: " + std::to_string(exit->code)});
    }
    return result;
  }

  void discover(unsigned long id, const fs::path &root) {
    using namespace std::chrono_literals;
    for (const char *name : {"cmake", "make", "bear", "gdb"}) {
      if (interrupted(id)) return;
      if (tools.count(name) && tools.at(name)) continue;
      Tool tool;
      tool.program = findTool(name);
      if (std::string_view(name) == "make" && tool.program.empty()) tool.program = findTool("gmake");
      if (!tool.program.empty()) {
        auto version = execute(id, {{u8(tool.program), "--version"}, root, {}}, false, false, 3s);
        const auto first = version.output.find('\n');
        if (version.success) tool.version = version.output.substr(0, first);
        if (std::string_view(name) == "make" && version.output.find("GNU Make") == std::string::npos)
          tool.version.clear();
        if (std::string_view(name) == "gdb" && tool) {
          const auto mi = execute(id, {{u8(tool.program), "--nx", "--interpreter=mi2", "--batch",
                                        "-ex", "quit"}, root, {}}, false, false, 3s);
          if (!mi.success || version.output.find("GNU gdb") == std::string::npos) tool.version.clear();
        }
        if (std::string_view(name) == "bear" && tool) {
          const auto help = execute(id, {{u8(tool.program), "--help"}, root, {}}, false, false, 3s);
          if (!help.success || (help.output.find("--output") == std::string::npos &&
                                help.output.find("-o ") == std::string::npos))
            tool.version.clear();
        }
        if (std::string_view(name) == "cmake" && tool) {
          const auto caps = execute(id, {{u8(tool.program), "-E", "capabilities"}, root, {}}, false, false, 3s);
          const auto json = nlohmann::json::parse(caps.output, nullptr, false);
          bool supported = false;
          if (json.is_object() && json.contains("fileApi") && json["fileApi"].is_object()) {
            for (const auto &request : json["fileApi"]["requests"])
              if (request.value("kind", "") == std::string("codemodel"))
                for (const auto &version : request["version"])
                  if (version.value("major", 0) == 2) supported = true;
          }
          if (!supported) tool.version.clear();
        }
      }
      if (!interrupted(id)) tools[name] = std::move(tool);
    }
  }

  bool dispatch(unsigned long id, const Request &request) {
    discover(id, request.root);
    if (interrupted(id)) return false;
    Model model;
    model.configuration = request.build.configuration;
    model.tools = tools;
    BuildAdapter *adapter = nullptr;
    for (auto &candidate : adapters) {
      if ((request.build.system == System::Auto && candidate->recognizes(request.root)) ||
          request.build.system == candidate->system()) {
        adapter = candidate.get();
        model.system = adapter->system();
        model.capabilities = adapter->capabilities(model);
        adapter->inspect(request, model);
        break;
      }
    }
    auto publish = [&] {
      Event event{Event::Kind::Metadata};
      event.model = std::make_shared<Model>(model);
      last = {event.model, adapter};
      post(id, std::move(event));
    };
    publish();
    if (request.action == Action::Inspect) return true;
    if (request.action == Action::BuildDebug && !tools.at("gdb")) {
      post(id, {Event::Kind::Output, "Tool unavailable: gdb"});
      return false;
    }

    const Execute run = [&](const Command &command, bool log) {
      return execute(id, command, log, false);
    };
    if (request.action != Action::Run) {
      if (!adapter) {
        post(id, {Event::Kind::Output, "No supported build system in this workspace."});
        return false;
      }
      const char *name = model.system == System::CMake ? "cmake" : "make";
      if (!tools.at(name)) {
        post(id, {Event::Kind::Output, std::string("Tool unavailable: ") + name});
        return false;
      }
      if (model.system == System::Make && request.action == Action::CaptureDatabase && !tools.at("bear")) {
        post(id, {Event::Kind::Output, "Tool unavailable: bear"});
        return false;
      }
      bool success;
      if (request.action == Action::Configure ||
          (request.action == Action::CaptureDatabase && model.system == System::CMake))
        success = adapter->configure(request, model, run);
      else {
        auto build = request;
        if ((request.action == Action::BuildRun || request.action == Action::BuildDebug) &&
            !request.run.target.empty())
          build.build.target = request.run.target;
        success = adapter->build(build, model, run);
      }
      publish();
      if (!success || (request.action != Action::BuildRun && request.action != Action::BuildDebug))
        return success;
    }

    const auto program = executable(request, model);
    if (program.empty()) {
      post(id, {Event::Kind::Output, "No unambiguous executable; select a target or set an executable in the run profile."});
      return false;
    }
    if (request.action == Action::BuildDebug) {
      Event event{Event::Kind::DebugLaunch};
      event.launch = std::make_shared<Launch>(
          Launch{tools.at("gdb").program, program, resolve(request.root, request.run.directory),
                 request.run.arguments, request.run.environment});
      post(id, std::move(event));
      return true;
    }
    Command command{{u8(program)}, resolve(request.root, request.run.directory), request.run.environment};
    command.arguments.insert(command.arguments.end(), request.run.arguments.begin(), request.run.arguments.end());
    return execute(id, command, true, true).success;
  }

  void loop() {
    using namespace std::chrono_literals;
    Request request;
    unsigned long id = 0;
    for (;;) {
      bool refresh = false;
      {
        std::unique_lock lock(mutex);
        const auto ready = [&] { return stopped || waiting.has_value(); };
        if (last.adapter) refresh = !changed.wait_for(lock, 2s, ready);
        else changed.wait(lock, ready);
        if (stopped) return;
        if (!refresh) {
          request = std::move(*waiting);
          waiting.reset();
          id = generation;
        }
      }
      if (refresh) {
        try {
          Model model;
          model.system = last.model->system;
          model.configuration = last.model->configuration;
          model.revision = last.model->revision;
          model.tools = last.model->tools;
          model.capabilities = last.adapter->capabilities(model);
          last.adapter->inspect(request, model);
          if (model.revision != last.model->revision || model.database != last.model->database) {
            if (model.revision == last.model->revision) model.targets = last.model->targets;
            Event event{Event::Kind::Metadata};
            event.model = std::make_shared<Model>(std::move(model));
            last.model = event.model;
            post(id, std::move(event));
          }
        } catch (const std::exception &) {
          // A concurrent external configure can replace the File API replies.
          // Keep the last published metadata and retry on the next tick.
        }
        continue;
      }
      last = {};
      const auto start = Clock::now();
      Event event{Event::Kind::Finished};
      try {
        event.success = dispatch(id, request);
      } catch (const std::exception &error) {
        post(id, {Event::Kind::Output, error.what()});
      }
      event.cancelled = interrupted(id);
      event.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
      post(id, std::move(event));
    }
  }
};

Jobs::Jobs() : state(std::make_unique<State>()) {}
Jobs::~Jobs() { stop(); }

void Jobs::submit(Request request) {
  {
    std::lock_guard lock(state->mutex);
    ++state->generation;
    state->cancelled = false;
    state->waiting = std::move(request);
    state->events.clear();
    state->input.clear();
  }
  state->changed.notify_one();
}

void Jobs::cancel() {
  {
    std::lock_guard lock(state->mutex);
    state->cancelled = true;
  }
  state->changed.notify_one();
}

void Jobs::send(std::string input) {
  {
    std::lock_guard lock(state->mutex);
    if (state->input.size() + input.size() <= 65536) state->input += input;
  }
  state->changed.notify_one();
}

std::vector<Event> Jobs::take() {
  std::lock_guard lock(state->mutex);
  return std::exchange(state->events, {});
}

void Jobs::stop() {
  {
    std::lock_guard lock(state->mutex);
    state->stopped = true;
  }
  state->changed.notify_one();
  if (state->worker.joinable()) state->worker.join();
}
} // namespace project
