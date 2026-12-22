#pragma once

#include "language.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// A compiler driver can inject arguments that never appear in a compilation
// database: Nix-style compiler wrappers add the include paths of the toolchain
// they wrap plus hardening macros, and drivers add a target and a default
// language standard. In-process parsers identify the driver by name without
// executing it, so those arguments stay invisible and system headers fail to
// resolve, cascading into diagnostics for unrelated code. ToolchainProbe asks
// the driver itself the way clangd's --query-driver does, converts the answer
// into flags appended to the compile command, and caches one result per
// compiler and language, refreshing it when the toolchain or the environment
// changes. Use from one thread (the language worker).
class ToolchainProbe {
public:
  // `arguments` is the compile command as stored in the database. Returns the
  // flags to append to it; empty when the compiler cannot be queried.
  std::vector<std::string> implicitArguments(const std::vector<std::string> &arguments,
                                             SourceLanguage language, const fs::path &directory);
  // Forgets cached knowledge whose compiler changed on disk or whose command
  // line token now resolves to another binary, and reports whether any did.
  bool expired();
  // The workspace changed; start over.
  void clear();

private:
  struct Knowledge {
    std::string token;            // compiler as written in the command
    fs::path directory, compiler; // probe working directory and resolved compiler
    std::uintmax_t size = 0;
    fs::file_time_type mtime{};
    bool probed = false, ok = false;
    std::vector<fs::path> includes;
    std::vector<std::string> defines;
    std::string target, standard;
  };
  Knowledge probe(const fs::path &compiler, const std::string &token, const fs::path &directory,
                  SourceLanguage language) const;
  std::vector<std::string> implicitFlags(const std::vector<std::string> &arguments,
                                         const Knowledge &knowledge) const;

  std::map<std::pair<fs::path, SourceLanguage>, Knowledge> cache;
};
