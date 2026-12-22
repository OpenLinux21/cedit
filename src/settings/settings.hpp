#pragma once

#include "file_io.hpp"
#include "palette.hpp"
#include "project.hpp"
#include "terminal_settings.hpp"

#include <map>
#include <vector>

struct ProjectSettings {
  std::string configuration = "Debug";
  std::map<std::string, project::BuildProfile> builds;
  std::string runProfile = "Default";
  std::map<std::string, project::RunProfile> runs;
};

struct SessionTab {
  fs::path file;
  int line = 1, byteColumn = 1;
};

struct Settings {
  static constexpr std::size_t sessionTabLimit = 64;
  std::string locale = "en_US", font, uiFont;
  int fontSize = 14;
  bool wrap = true;
  std::map<std::string, std::string> shortcuts;
  ColorOverrides interfaceOverrides, syntaxOverrides;
  terminal::TerminalSettings terminal;

  int width = 1200, height = 800, treeWidth = 240, panelHeight = 160;
  bool panelCollapsed = true;
  fs::path workspace, compilationDirectory;
  std::vector<fs::path> recentFiles;
  std::vector<SessionTab> sessionTabs;
  fs::path activeSessionFile;
  std::map<std::string, ProjectSettings> projects;

  static Settings load();
  bool savePreferences(std::string &error) const;
  bool save(std::string &error) const;
};
