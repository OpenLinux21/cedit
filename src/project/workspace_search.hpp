#pragma once

#include "workspace_files.hpp"

namespace workspace_files {

struct TextMatch {
  fs::path file;
  int line, column; // one-based line and UTF-8 byte column
  std::string preview;
};

struct TextSearch {
  std::vector<TextMatch> matches;
  bool incomplete = false;
};

TextSearch searchFiles(const fs::path &root, const FileIndex &index, const std::string &text,
                       std::string pathFilter, const std::atomic<bool> &cancel);

}
