#pragma once

#include "file_io.hpp"

#include <atomic>
#include <map>
#include <optional>

namespace project {

struct GitStatus {
  fs::path root, metadata;
  std::map<fs::path, std::string> files;
};

// Runs Git in the workspace; call only from a worker.
GitStatus readGitStatus(const fs::path &workspace, const fs::path &root, const fs::path &metadata);
std::optional<std::string> listGitFiles(const fs::path &workspace, const std::atomic<bool> &cancel, bool &truncated);

}
