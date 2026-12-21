#include "build_adapter.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace project {
namespace {
using Json = nlohmann::json;

fs::path buildDirectory(const Request &request) {
  if (!request.build.directory.empty()) return resolve(request.root, request.build.directory);
  return request.root / ".cedit" / "build" /
         (request.build.configuration == "Release" ? "Release" : "Debug");
}

Json load(const fs::path &file) {
  std::ifstream input(file);
  return Json::parse(input, nullptr, false);
}

fs::path replyIndex(const fs::path &reply) {
  std::error_code error;
  fs::path latest;
  for (fs::directory_iterator item(reply, error), end; !error && item != end; item.increment(error)) {
    const auto name = u8(item->path().filename());
    if (name.rfind("index-", 0) == 0 && item->path().extension() == ".json" && item->path() > latest)
      latest = item->path();
  }
  return latest;
}

Json replyObject(const fs::path &reply, const std::string &name) {
  const auto file = fromU8(name);
  if (file.empty() || file != file.filename() || file.extension() != ".json") return {};
  return load(reply / file);
}

Json profileSettings(const Request &request) {
  const auto &profile = request.build;
  return {{"root", u8(request.root)}, {"configuration", profile.configuration},
          {"generator", profile.generator}, {"preset", profile.preset},
          {"cc", profile.cCompiler}, {"cxx", profile.cxxCompiler},
          {"toolchain", u8(profile.toolchain)}, {"variables", profile.variables}};
}

class CMake final : public BuildAdapter {
public:
  System system() const override { return System::CMake; }
  bool recognizes(const fs::path &root) const override { return regular(root / "CMakeLists.txt"); }
  Capabilities capabilities(const Model &model) const override {
    const bool cmake = static_cast<bool>(model.tools.at("cmake"));
    return {cmake, true, true, cmake, true};
  }

  void inspect(const Request &request, Model &model) override {
    const auto directory = buildDirectory(request);
    model.database = regular(directory / "compile_commands.json")
                       ? directory / "compile_commands.json" : fs::path{};
    const auto reply = directory / ".cmake/api/v1/reply";
    std::error_code error;
    const auto stamp = fs::last_write_time(reply, error);
    if (reply != cachedReply || stamp != cachedStamp) {
      cachedReply = reply;
      cachedStamp = stamp;
      latestIndex = error ? fs::path{} : replyIndex(reply);
    }
    const auto &index = latestIndex;
    if (index.empty()) {
      model.targets.clear();
      model.revision = 0;
      return;
    }
    if (index != cachedIndex || cachedConfiguration != request.build.configuration) {
      try {
        loadTargets(reply, index, request);
        cachedIndex = index;
        cachedConfiguration = request.build.configuration;
        ++revision;
      } catch (const Json::exception &) {
        return;
      }
    }
    if (model.revision != revision) model.targets = targets;
    model.revision = revision;
    model.capabilities.compileDatabase = exportsDatabase;
  }

  bool configure(const Request &request, Model &model, const Execute &execute) override {
    const auto directory = buildDirectory(request);
    const auto query = directory / ".cmake/api/v1/query";
    std::error_code error;
    fs::create_directories(query, error);
    if (error || !std::ofstream(query / "codemodel-v2")) return false;
    Command command{{u8(model.tools.at("cmake").program)}, request.root, {}};
    auto &args = command.arguments;
    const auto &profile = request.build;
    if (!profile.preset.empty()) args.insert(args.end(), {"--preset", profile.preset});
    args.insert(args.end(), {"-S", u8(request.root), "-B", u8(directory),
                             "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                             "-DCMAKE_BUILD_TYPE=" + profile.configuration});
    if (!profile.generator.empty()) args.insert(args.end(), {"-G", profile.generator});
    if (!profile.toolchain.empty())
      args.push_back("-DCMAKE_TOOLCHAIN_FILE=" + u8(resolve(request.root, profile.toolchain)));
    if (!profile.cCompiler.empty()) args.push_back("-DCMAKE_C_COMPILER=" + profile.cCompiler);
    if (!profile.cxxCompiler.empty()) args.push_back("-DCMAKE_CXX_COMPILER=" + profile.cxxCompiler);
    for (const auto &[name, value] : profile.variables) args.push_back("-D" + name + "=" + value);
    const bool ok = execute(command, true).success;
    if (ok) {
      std::string error;
      if (!writeFile(directory / ".cmake/api/v1/cedit-profile.json", profileSettings(request).dump(), error))
        return false;
      // Re-read the reply even when the filesystem uses coarse timestamps.
      cachedReply.clear();
      inspect(request, model);
    }
    return ok;
  }

  bool build(const Request &request, Model &model, const Execute &execute) override {
    const auto directory = buildDirectory(request);
    if ((!regular(directory / "CMakeCache.txt") ||
         load(directory / ".cmake/api/v1/cedit-profile.json") != profileSettings(request)) &&
        !configure(request, model, execute))
      return false;
    Command command{{u8(model.tools.at("cmake").program), "--build", u8(directory),
                     "--config", request.build.configuration}, directory, {}};
    if (!request.build.target.empty()) {
      if (request.build.target.front() == '-') return false;
      command.arguments.insert(command.arguments.end(), {"--target", request.build.target});
    }
    const bool ok = execute(command, true).success;
    inspect(request, model);
    return ok;
  }

private:
  fs::path cachedIndex;
  fs::path cachedReply, latestIndex;
  fs::file_time_type cachedStamp{};
  std::string cachedConfiguration;
  bool exportsDatabase = false;
  std::vector<Target> targets;
  std::map<fs::path, Target> cachedTargets;
  unsigned long revision = 0;

  void loadTargets(const fs::path &reply, const fs::path &index, const Request &request) {
    const auto contents = load(index);
    const auto generator = contents.at("cmake").at("generator").at("name").get<std::string>();
    const auto model = contents.at("reply").at("codemodel-v2");
    const auto codemodel = replyObject(reply, model.at("jsonFile").get<std::string>());
    const auto source = fromU8(codemodel.at("paths").at("source").get<std::string>());
    const auto directory = fromU8(codemodel.at("paths").at("build").get<std::string>());
    targets.clear();
    exportsDatabase = generator.find("Makefiles") != generator.npos || generator.find("Ninja") != generator.npos;
    if (!samePath(source, request.root) || !samePath(directory, buildDirectory(request))) return;
    std::map<fs::path, Target> updated;
    for (const auto &configuration : codemodel.at("configurations")) {
      const auto name = configuration.at("name").get<std::string>();
      if (!name.empty() && name != request.build.configuration) continue;
      const auto &projects = configuration.at("projects");
      for (const auto &entry : configuration.at("targets")) {
        const auto filename = entry.at("jsonFile").get<std::string>();
        const auto key = reply / fromU8(filename);
        const auto previous = cachedTargets.find(key);
        if (previous != cachedTargets.end()) {
          targets.push_back(previous->second);
          updated.emplace(key, previous->second);
          continue;
        }
        const auto json = replyObject(reply, filename);
        if (!json.is_object()) continue;
        Target target;
        target.id = json.at("id").get<std::string>();
        target.name = json.at("name").get<std::string>();
        target.type = json.at("type").get<std::string>();
        target.project = projects.at(entry.at("projectIndex").get<size_t>()).at("name").get<std::string>();
        target.sourceDirectory = resolve(source, fromU8(json.at("paths").at("source").get<std::string>()));
        for (const auto &dependency : json.value("dependencies", Json::array()))
          target.dependencies.push_back(dependency.at("id").get<std::string>());
        for (const auto &item : json.value("sources", Json::array()))
          target.sources.push_back(resolve(source, fromU8(item.at("path").get<std::string>())));
        for (const auto &item : json.value("artifacts", Json::array()))
          target.artifacts.push_back(resolve(directory, fromU8(item.at("path").get<std::string>())));
        targets.push_back(target);
        updated.emplace(key, std::move(target));
      }
    }
    cachedTargets.swap(updated);
  }
};
} // namespace

std::unique_ptr<BuildAdapter> cmakeAdapter() { return std::make_unique<CMake>(); }
} // namespace project
