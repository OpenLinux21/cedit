#include "settings.hpp"
#include "i18n.hpp"
#include "native_files.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <type_traits>

namespace {
using Json = nlohmann::json;

Json readJson(const fs::path &directory, const char *name) {
  if (directory.empty()) return Json::object();
  std::error_code ec;
  const auto path = directory / name;
  if (fs::file_size(path, ec) > 1024 * 1024 || ec) return Json::object();
  FileData data;
  std::string error;
  if (!readFile(path, data, error)) return Json::object();
  auto value = Json::parse(data.text, nullptr, false);
  return value.is_object() ? value : Json::object();
}

template<typename T>
T value(const Json &object, const char *key, T fallback) {
  try {
    if constexpr (std::is_same_v<T, int>) {
      if (!object.contains(key) || !object.at(key).is_number_integer()) return fallback;
      auto numeric = object.at(key).get<double>();
      return numeric >= INT_MIN && numeric <= INT_MAX ? static_cast<int>(numeric) : fallback;
    } else {
      return object.value(key, fallback);
    }
  } catch (const Json::exception &) {
    return fallback;
  }
}

bool writeJson(const fs::path &directory, const char *name, const Json &json, std::string &error) {
  if (directory.empty()) {
    error = tr("No absolute home directory available for settings");
    return false;
  }
  std::error_code ec;
  fs::create_directories(directory, ec);
  if (ec) {
    error = ec.message();
    return false;
  }
  const auto path = directory / name;
  if (writeFile(path, json.dump(2, ' ', false, Json::error_handler_t::replace) + '\n', error))
    return true;
  error = u8(path) + ": " + error;
  return false;
}

ColorOverrides readColors(const Json &config, const char *key) {
  ColorOverrides colors;
  const auto values = config.find(key);
  if (values != config.end() && values->is_object())
    for (auto it = values->begin(); it != values->end(); ++it)
      if (it->is_string())
        if (const auto rgb = parseColor(it->get_ref<const std::string &>()))
          colors[it.key()] = *rgb;
  return colors;
}

Json writeColors(const ColorOverrides &colors) {
  auto json = Json::object();
  for (const auto &[id, rgb] : colors) json[id] = colorText(rgb);
  return json;
}

terminal::TerminalSettings readTerminal(const Json &object) {
  terminal::TerminalSettings settings;
  settings.font = value(object, "font", settings.font);
  settings.shell = value(object, "shell", settings.shell);
  settings.arguments = value(object, "arguments", settings.arguments);
  settings.environment = value(object, "environment", settings.environment);
  settings.fontSize = std::clamp(value(object, "fontSize", settings.fontSize), 8, 48);
  settings.lineSpacing = std::clamp(value(object, "lineSpacing", settings.lineSpacing), 0, 20);
  settings.characterSpacing = std::clamp(value(object, "characterSpacing", settings.characterSpacing), 0, 12);
  settings.padding = std::clamp(value(object, "padding", settings.padding), 0, 32);
  settings.history = std::clamp(value(object, "history", settings.history), 0, 20000);
  settings.theme = static_cast<terminal::TerminalSettings::Theme>(std::clamp(value(object, "theme", 0), 0, 2));
  settings.cursor = static_cast<terminal::TerminalSettings::Cursor>(std::clamp(value(object, "cursor", 0), 0, 2));
  settings.scrollbar = static_cast<terminal::TerminalSettings::Scrollbar>(std::clamp(value(object, "scrollbar", 0), 0, 2));
  settings.blink = value(object, "blink", settings.blink);
  const auto colors = value(object, "colors", Json::object());
  const auto read = [&colors](const std::string &key) { return parseColor(value(colors, key.c_str(), std::string{})); };
  settings.foreground = read("foreground");
  settings.background = read("background");
  settings.cursorColor = read("cursor");
  settings.selection = read("selection");
  for (size_t i = 0; i < settings.palette.size(); ++i) settings.palette[i] = read(std::to_string(i));
  return settings;
}

Json writeTerminal(const terminal::TerminalSettings &settings) {
  ColorOverrides colors;
  const auto write = [&colors](const std::string &key, std::optional<std::uint32_t> rgb) {
    if (rgb) colors.emplace(key, *rgb);
  };
  write("foreground", settings.foreground);
  write("background", settings.background);
  write("cursor", settings.cursorColor);
  write("selection", settings.selection);
  for (size_t i = 0; i < settings.palette.size(); ++i) write(std::to_string(i), settings.palette[i]);
  return {{"font", settings.font}, {"shell", settings.shell}, {"arguments", settings.arguments},
          {"environment", settings.environment}, {"fontSize", settings.fontSize},
          {"lineSpacing", settings.lineSpacing}, {"characterSpacing", settings.characterSpacing},
          {"padding", settings.padding}, {"history", settings.history}, {"theme", static_cast<int>(settings.theme)},
          {"cursor", static_cast<int>(settings.cursor)}, {"scrollbar", static_cast<int>(settings.scrollbar)},
          {"blink", settings.blink}, {"colors", writeColors(colors)}};
}

ProjectSettings readProject(const Json &object) {
  ProjectSettings settings;
  settings.configuration = value(object, "configuration", settings.configuration);
  settings.runProfile = value(object, "runProfile", settings.runProfile);
  const auto builds = value(object, "builds", Json::object());
  for (auto item = builds.begin(); builds.is_object() && item != builds.end(); ++item) {
    project::BuildProfile profile;
    profile.configuration = item.key();
    const auto kind = value(*item, "system", 0);
    if (kind >= 0 && kind <= 2) profile.system = static_cast<project::System>(kind);
    profile.target = value(*item, "target", std::string{});
    profile.generator = value(*item, "generator", std::string{});
    profile.preset = value(*item, "preset", std::string{});
    profile.cCompiler = value(*item, "cCompiler", std::string{});
    profile.cxxCompiler = value(*item, "cxxCompiler", std::string{});
    profile.directory = fromU8(value(*item, "directory", std::string{}));
    profile.toolchain = fromU8(value(*item, "toolchain", std::string{}));
    profile.variables = value(*item, "variables", std::map<std::string, std::string>{});
    settings.builds.emplace(item.key(), std::move(profile));
  }
  const auto runs = value(object, "runs", Json::object());
  for (auto item = runs.begin(); runs.is_object() && item != runs.end(); ++item) {
    project::RunProfile profile;
    profile.target = value(*item, "target", std::string{});
    profile.program = fromU8(value(*item, "program", std::string{}));
    profile.directory = fromU8(value(*item, "directory", std::string{}));
    profile.arguments = value(*item, "arguments", std::vector<std::string>{});
    profile.environment = value(*item, "environment", std::map<std::string, std::string>{});
    settings.runs.emplace(item.key(), std::move(profile));
  }
  return settings;
}

Json writeProjects(const std::map<std::string, ProjectSettings> &projects) {
  Json result = Json::object();
  for (const auto &[root, settings] : projects) {
    Json builds = Json::object(), runs = Json::object();
    for (const auto &[name, profile] : settings.builds)
      builds[name] = {{"system", static_cast<int>(profile.system)}, {"target", profile.target},
                      {"generator", profile.generator}, {"preset", profile.preset},
                      {"cCompiler", profile.cCompiler}, {"cxxCompiler", profile.cxxCompiler},
                      {"directory", u8(profile.directory)}, {"toolchain", u8(profile.toolchain)},
                      {"variables", profile.variables}};
    for (const auto &[name, profile] : settings.runs)
      runs[name] = {{"target", profile.target}, {"program", u8(profile.program)},
                    {"directory", u8(profile.directory)}, {"arguments", profile.arguments},
                    {"environment", profile.environment}};
    result[root] = {{"configuration", settings.configuration}, {"runProfile", settings.runProfile},
                    {"builds", std::move(builds)}, {"runs", std::move(runs)}};
  }
  return result;
}
}

Settings Settings::load() {
  Settings settings;
  const auto config = readJson(userDirectory(false), "settings.json");
  settings.locale = value(config, "locale", settings.locale);
  settings.font = value(config, "font", settings.font);
  settings.uiFont = value(config, "uiFont", settings.uiFont);
  settings.fontSize = std::clamp(value(config, "fontSize", settings.fontSize), 8, 48);
  settings.wrap = value(config, "wordWrap", settings.wrap);
  const auto bindings = config.find("shortcuts");
  if (bindings != config.end() && bindings->is_object())
    for (auto it = bindings->begin(); it != bindings->end(); ++it)
      if (it->is_string()) settings.shortcuts[it.key()] = it->get<std::string>();
  settings.interfaceOverrides = readColors(config, "interfaceColors");
  settings.syntaxOverrides = readColors(config, "syntaxColors");
  settings.terminal = readTerminal(value(config, "terminal", Json::object()));
  const auto projects = value(config, "projects", Json::object());
  for (auto item = projects.begin(); projects.is_object() && item != projects.end(); ++item)
    if (item->is_object()) settings.projects.emplace(item.key(), readProject(*item));

  const auto state = readJson(userDirectory(true), "session.json");
  settings.width = std::clamp(value(state, "width", settings.width), 720, 7680);
  settings.height = std::clamp(value(state, "height", settings.height), 460, 4320);
  settings.treeWidth = std::clamp(value(state, "treeWidth", settings.treeWidth), 120, 4000);
  settings.panelHeight = std::clamp(value(state, "panelHeight", settings.panelHeight), 90, 2000);
  settings.panelCollapsed = value(state, "panelCollapsed", settings.panelCollapsed);
  settings.workspace = fromU8(value(state, "workspace", std::string{}));
  settings.compilationDirectory = fromU8(value(state, "compilationDirectory", std::string{}));
  const auto recent = state.find("recentFiles");
  if (recent != state.end() && recent->is_array())
    for (const auto &entry : *recent) {
      if (!entry.is_string()) continue;
      auto path = fromU8(entry.get<std::string>());
      if (path.is_absolute()) settings.recentFiles.push_back(std::move(path));
      if (settings.recentFiles.size() >= 32) break;
    }
  const auto sessionPath = [](const std::string &name) {
    if (name.find('\0') != name.npos) return fs::path{};
    const auto path = fromU8(name);
    return path.is_absolute() ? path : fs::path{};
  };
  settings.activeSessionFile = sessionPath(value(state, "activeFile", std::string{}));
  const auto tabs = state.find("tabs");
  if (tabs != state.end() && tabs->is_array())
    for (const auto &entry : *tabs) {
      if (!entry.is_object()) continue;
      auto file = sessionPath(value(entry, "file", std::string{}));
      if (file.empty()) continue;
      settings.sessionTabs.push_back({std::move(file), std::max(1, value(entry, "line", 1)),
                                      std::max(1, value(entry, "byteColumn", 1))});
      if (settings.sessionTabs.size() == sessionTabLimit) break;
    }
  return settings;
}

bool Settings::savePreferences(std::string &error) const {
  const Json config = {{"locale", locale}, {"font", font}, {"uiFont", uiFont}, {"fontSize", fontSize},
                        {"wordWrap", wrap}, {"shortcuts", shortcuts},
                        {"interfaceColors", writeColors(interfaceOverrides)},
                        {"syntaxColors", writeColors(syntaxOverrides)}, {"projects", writeProjects(projects)},
                        {"terminal", writeTerminal(terminal)}};
  return writeJson(userDirectory(false), "settings.json", config, error);
}

bool Settings::save(std::string &error) const {
  Json recent = Json::array();
  for (const auto &path : recentFiles) recent.push_back(u8(path));
  Json tabs = Json::array();
  for (const auto &tab : sessionTabs)
    tabs.push_back({{"file", u8(tab.file)}, {"line", tab.line}, {"byteColumn", tab.byteColumn}});
  const Json state = {{"width", width}, {"height", height}, {"treeWidth", treeWidth},
                      {"panelHeight", panelHeight}, {"panelCollapsed", panelCollapsed},
                      {"workspace", u8(workspace)}, {"compilationDirectory", u8(compilationDirectory)},
                      {"recentFiles", std::move(recent)}, {"tabs", std::move(tabs)},
                      {"activeFile", u8(activeSessionFile)}};
  std::string stateError;
  const bool configOk = savePreferences(error);
  const bool stateOk = writeJson(userDirectory(true), "session.json", state, stateError);
  if (!stateOk) error += (error.empty() ? "" : "\n") + stateError;
  return configOk && stateOk;
}
