#pragma once

#include "project.hpp"

namespace project {

struct Command {
  std::vector<std::string> arguments;
  fs::path directory;
  std::map<std::string, std::string> environment;
};

struct Result {
  bool success = false;
  int code = -1;
  std::string output;
};

using Execute = std::function<Result(const Command &, bool log)>;

// Each adapter owns its tool protocol. An Inspect action only reads persisted metadata.
class BuildAdapter {
public:
  virtual ~BuildAdapter() = default;
  virtual System system() const = 0;
  virtual bool recognizes(const fs::path &root) const = 0;
  virtual Capabilities capabilities(const Model &model) const = 0;
  virtual void inspect(const Request &request, Model &model) = 0;
  virtual bool configure(const Request &request, Model &model, const Execute &execute) = 0;
  virtual bool build(const Request &request, Model &model, const Execute &execute) = 0;
};

std::unique_ptr<BuildAdapter> cmakeAdapter();
std::unique_ptr<BuildAdapter> makeAdapter();
bool regular(const fs::path &path);
bool isExecutable(const fs::path &path);
fs::path resolve(const fs::path &directory, const fs::path &path);

} // namespace project
