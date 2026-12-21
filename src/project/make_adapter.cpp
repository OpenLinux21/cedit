#include "build_adapter.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <set>
#include <sstream>

namespace project {
namespace {
fs::path directory(const Request &request) {
  return resolve(request.root, request.build.directory);
}

Command commandFor(const Request &request, const Model &model) {
  Command command{{u8(model.tools.at("make").program)}, directory(request), {}};
  if (command.directory != request.root) {
    for (const char *name : {"GNUmakefile", "makefile", "Makefile"}) {
      const auto script = request.root / name;
      if (!regular(script)) continue;
      command.arguments.insert(command.arguments.end(), {"-f", u8(script)});
      break;
    }
  }
  if (!request.build.cCompiler.empty()) command.arguments.push_back("CC=" + request.build.cCompiler);
  if (!request.build.cxxCompiler.empty()) command.arguments.push_back("CXX=" + request.build.cxxCompiler);
  // These are conventions, and only affect projects whose rules consume them.
  command.arguments.push_back("CONFIG=" + request.build.configuration);
  for (const auto &[name, value] : request.build.variables) command.arguments.push_back(name + "=" + value);
  return command;
}

class Make final : public BuildAdapter {
public:
  System system() const override { return System::Make; }
  bool recognizes(const fs::path &root) const override {
    return regular(root / "GNUmakefile") || regular(root / "makefile") || regular(root / "Makefile");
  }
  Capabilities capabilities(const Model &model) const override {
    const bool make = static_cast<bool>(model.tools.at("make"));
    return {false, make, false, make && static_cast<bool>(model.tools.at("bear")), make};
  }

  void inspect(const Request &request, Model &model) override {
    const auto output = directory(request) / "compile_commands.json";
    const auto root = request.root / "compile_commands.json";
    model.database = regular(output) ? output : regular(root) ? root : fs::path{};
    if (indexedRoot == request.root && indexedDirectory == directory(request) &&
        indexedConfig == request.build.configuration) {
      if (model.revision != revision) model.targets = indexedTargets;
      model.revision = revision;
    } else {
      model.targets.clear();
      model.revision = 0;
    }
  }

  bool configure(const Request &request, Model &model, const Execute &execute) override {
    auto command = commandFor(request, model);
    command.arguments.insert(command.arguments.end(), {"-p", "-q", "--no-print-directory"});
    command.environment["LC_ALL"] = "C";
    auto result = execute(command, false);
    if (result.code != 0 && result.code != 1) return false;
    // GNU Make's printed database, not the contents of a Makefile.
    std::set<std::string> names;
    std::istringstream input(result.output);
    std::string line;
    bool files = false, notTarget = false;
    while (std::getline(input, line)) {
      if (line == "# Files") files = true;
      if (line.rfind("# files hash-table", 0) == 0) break;
      if (!files || line.empty()) continue;
      if (line == "# Not a target:") {
        notTarget = true;
        continue;
      }
      if (line.front() == '#' || line.front() == '\t') continue;
      const auto colon = line.find(':');
      if (!notTarget && colon != std::string::npos && colon > 0) {
        auto name = line.substr(0, colon);
        if (name.front() != '.' && name.front() != '-' &&
            name.find_first_of(" \t%=$") == std::string::npos)
          names.insert(std::move(name));
      }
      notTarget = false;
    }
    indexedRoot = request.root;
    indexedDirectory = directory(request);
    indexedConfig = request.build.configuration;
    ++revision;
    indexedTargets.clear();
    for (const auto &name : names) {
      Target target;
      target.id = target.name = name;
      target.sourceDirectory = request.root;
      indexedTargets.push_back(std::move(target));
    }
    updateArtifacts(request);
    inspect(request, model);
    return true;
  }

  bool build(const Request &request, Model &model, const Execute &execute) override {
    auto command = commandFor(request, model);
    if (!request.build.target.empty()) {
      if (request.build.target.front() == '-' || request.build.target.find('=') != std::string::npos)
        return false;
      command.arguments.push_back(request.build.target);
    }
    const bool forced = request.action == Action::CaptureDatabase;
    const auto output = command.directory / "compile_commands.json";
    const auto &bear = model.tools.at("bear");
    if (!bear || (!forced && (regular(output) || regular(request.root / "compile_commands.json")))) {
      if (forced) return false;
      const bool ok = execute(command, true).success;
      if (ok) updateArtifacts(request);
      inspect(request, model);
      return ok;
    }
    const auto captureId = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temporary = command.directory /
                           ("compile_commands.cedit-" + std::to_string(captureId) + ".json");
    // Keep normal builds incremental. An explicit refresh captures even up-to-date files.
    const auto mode = bear.version.find(" 2.") != std::string::npos ? "-o" : "--output";
    std::vector<std::string> arguments{u8(bear.program), mode, u8(temporary)};
    if (mode == std::string("--output")) arguments.push_back("--");
    arguments.insert(arguments.end(), command.arguments.begin(), command.arguments.end());
    if (forced) arguments.push_back("-B");
    command.arguments = std::move(arguments);
    std::error_code error;
    const bool captured = execute(command, true).success;
    std::ifstream input(temporary);
    auto entries = nlohmann::json::parse(input, nullptr, false);
    input.close();
    const bool ok = captured && entries.is_array() && !entries.empty();
    if (ok) fs::rename(temporary, output, error);
    const bool published = ok && !error;
    if (!published) fs::remove(temporary, error);
    if (captured) updateArtifacts(request);
    inspect(request, model);
    return captured && (!forced || published);
  }

private:
  fs::path indexedRoot, indexedDirectory;
  std::string indexedConfig;
  std::vector<Target> indexedTargets;
  unsigned long revision = 0;

  void updateArtifacts(const Request &request) {
    if (indexedRoot != request.root || indexedDirectory != directory(request) ||
        indexedConfig != request.build.configuration) return;
    for (auto &target : indexedTargets) {
      const auto candidate = resolve(indexedDirectory, fromU8(target.name));
      const auto runnable = isExecutable(candidate);
      if (runnable == !target.artifacts.empty()) continue;
      if (runnable) target.artifacts = {candidate};
      else target.artifacts.clear();
      target.type = runnable ? "EXECUTABLE" : "";
      ++revision;
    }
  }
};
} // namespace

std::unique_ptr<BuildAdapter> makeAdapter() { return std::make_unique<Make>(); }
} // namespace project
