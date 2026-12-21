#pragma once

#include "file_io.hpp"

#include <map>
#include <vector>

struct Settings {
  std::string locale = "en_US", font;
  int fontSize = 14;
  bool wrap = true;
  std::map<std::string, std::string> shortcuts;

  int width = 1200, height = 800, treeWidth = 240, panelHeight = 160;
  bool panelCollapsed = false;
  fs::path workspace, compilationDirectory;
  std::vector<fs::path> recentFiles;

  static Settings load();
  bool save(std::string &error) const;
};
