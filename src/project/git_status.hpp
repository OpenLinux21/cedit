#pragma once

#include "file_io.hpp"

#include <map>

namespace project {

struct GitStatus {
  fs::path root, metadata;
  std::map<fs::path, std::string> files;
};

// Runs Git in the workspace; call only from a worker.
GitStatus readGitStatus(const fs::path &workspace, const fs::path &root, const fs::path &metadata);

}
