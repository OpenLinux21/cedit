#pragma once

#include "file_io.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace project {

enum class System { Auto, CMake, Make };
enum class Action { Inspect, Configure, Build, CaptureDatabase, BuildRun, Run, BuildDebug };

struct BuildProfile {
  System system = System::Auto;
  std::string configuration = "Debug";
  std::string target, generator, preset, cCompiler, cxxCompiler;
  fs::path directory, toolchain;
  std::map<std::string, std::string> variables;
};

struct RunProfile {
  std::string target;
  fs::path program, directory;
  std::vector<std::string> arguments;
  std::map<std::string, std::string> environment;
};

struct Capabilities {
  bool configure = false, targets = false, dependencies = false;
  bool compileDatabase = false, artifacts = false;
};

struct Tool {
  fs::path program;
  std::string version;
  explicit operator bool() const { return !program.empty() && !version.empty(); }
};

struct Target {
  std::string id, name, type, project;
  fs::path sourceDirectory;
  std::vector<std::string> dependencies;
  std::vector<fs::path> sources, artifacts;
};

struct Model {
  System system = System::Auto;
  std::string configuration;
  Capabilities capabilities;
  std::vector<Target> targets;
  fs::path database;
  std::map<std::string, Tool> tools;
  unsigned long revision = 0;
};

struct Location {
  fs::path file;
  int line = 0, column = 0;
  explicit operator bool() const { return line > 0 && !file.empty(); }
};

struct Launch {
  fs::path debugger, program, directory;
  std::vector<std::string> arguments;
  std::map<std::string, std::string> environment;
};

struct Event {
  enum class Kind { Output, Metadata, Finished, DebugLaunch };
  Kind kind;
  std::string text;
  Location location;
  std::shared_ptr<const Model> model;
  bool success = false, cancelled = false;
  std::chrono::milliseconds elapsed{};
  std::shared_ptr<const Launch> launch;
};

struct Request {
  fs::path root;
  BuildProfile build;
  RunProfile run;
  Action action = Action::Inspect;
};

// UI-thread interface; all tool discovery, execution and metadata loading run on the worker.
class Jobs {
public:
  Jobs();
  ~Jobs();
  void submit(Request request);
  void cancel();
  void send(std::string input);
  std::vector<Event> take();
  void stop();

private:
  struct State;
  std::unique_ptr<State> state;
};

fs::path executable(const Request &request, const Model &model);

} // namespace project
