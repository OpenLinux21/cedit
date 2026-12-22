#pragma once

#include "language.hpp"
#include "toolchain_probe.hpp"

#include <map>
#include <optional>
#include <set>

struct CompileCommand {
  fs::path directory, source;
  std::vector<std::string> arguments;
  SourceLanguage language = SourceLanguage::None;

  bool operator==(const CompileCommand &other) const;
};

// The language worker loads a database on first use and after its on-disk
// stamp changes. Commands carry the arguments the compiler driver injects
// implicitly (system include paths, macros, target), so in-process parsing
// sees the same view as a real build even behind Nix-style wrappers.
class CompilationIndex {
public:
  void workspace(fs::path root, fs::path directory, std::string configuration);
  bool refresh(const fs::path &source);
  std::optional<CompileCommand> command(const fs::path &source) const;
  void recordIncludes(const fs::path &source, const std::vector<fs::path> &files);

private:
  struct Database {
    fs::file_time_type mtime{};
    std::uintmax_t size = 0;
    bool loaded = false;
    bool outdated = false; // probed toolchain knowledge changed; reload even when the file stamp matches
    std::map<fs::path, CompileCommand> commands;
    std::multimap<fs::path, fs::path> stems, directories;
    std::map<fs::path, std::set<fs::path>> owners, includes;
  };
  fs::path root, overrideDirectory;
  std::string configuration;
  std::map<fs::path, fs::path> sources;
  std::map<fs::path, Database> databases;
  ToolchainProbe probe;
};
