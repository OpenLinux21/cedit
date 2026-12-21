#pragma once

#include "file_io.hpp"

#include <cstdio>

FILE *openTemporaryFile(const fs::path &target, fs::path &temporary);
bool syncFile(FILE *file);
bool replaceFile(const fs::path &temporary, const fs::path &target, std::string &error);
fs::path userDirectory(bool state);
