#pragma once

#include "language.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// A compiler driver can inject arguments that never appear in a compilation
// database: Nix-style compiler wrappers add the include paths of the toolchain
// they wrap plus hardening macros, and drivers add a target and a default
// language standard. In-process parsers identify the driver by name without
// executing it, so those arguments stay invisible and system headers fail to
// resolve, cascading into diagnostics for unrelated code. ToolchainProbe asks
// the driver itself the way clangd's --query-driver does, converts the answer
// into flags added to the compile command. Use from one thread (the language worker).
class ToolchainProbe {
public:
  static void removeLaunchers(std::vector<std::string> &arguments);
  void augment(std::vector<std::string> &arguments, SourceLanguage language, const fs::path &directory);
  // Check for environment and compiler changes before using cached commands.
  bool expired();
  void clear();

private:
  using Key = std::tuple<std::string, fs::path, SourceLanguage, std::vector<std::string>>;
  struct Compiler {
    fs::path path;
    std::uint64_t device = 0, inode = 0, size = 0;
    std::int64_t modifiedSeconds = 0, modifiedNanoseconds = 0;

    bool operator==(const Compiler &) const = default;
  };
  struct Knowledge {
    Compiler compiler;
    bool ok = false;
    std::vector<fs::path> includes;
    std::vector<fs::path> quoteIncludes;
    std::vector<std::string> defines;
    std::vector<std::pair<std::string, std::string>> forcedIncludes;
    std::vector<std::string> searchOptions;
    std::string target, standard;
    std::string sysroot, multilib;
  };
  static Compiler identify(const std::string &token, const fs::path &directory);
  static Knowledge probe(Compiler compiler, const fs::path &directory, SourceLanguage language,
                         const std::vector<std::string> &options);
  std::vector<std::string> implicitFlags(const std::vector<std::string> &arguments,
                                         const Knowledge &knowledge, const fs::path &directory) const;

  std::vector<std::string> environment;
  std::map<Key, Knowledge> cache;
};
