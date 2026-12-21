#pragma once

#include "file_io.hpp"

namespace workspace_files {
std::error_code createEmpty(const fs::path &path);
std::error_code moveExclusive(const fs::path &source, const fs::path &target);
bool isDirectoryLink(const fs::path &path);
std::error_code reveal(const fs::path &path);
}
