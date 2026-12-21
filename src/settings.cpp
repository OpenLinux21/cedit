#include "settings.hpp"
#include "i18n.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <type_traits>

namespace {
using Json = nlohmann::json;

fs::path absoluteEnvironment(const char *name) {
#ifdef _WIN32
  std::wstring key = fs::path(name).wstring();
  const wchar_t *value = _wgetenv(key.c_str());
  const fs::path path = value ? fs::path(value) : fs::path();
#else
  const char *value = std::getenv(name);
  const auto path = value ? fromU8(value) : fs::path();
#endif
  return path.is_absolute() ? path : fs::path{};
}

fs::path userDirectory(bool state) {
  auto home = absoluteEnvironment(state ? "XDG_STATE_HOME" : "XDG_CONFIG_HOME");
  if (!home.empty()) return home / "cedit";
#ifdef _WIN32
  home = absoluteEnvironment(state ? "LOCALAPPDATA" : "APPDATA");
  if (!home.empty()) return home / "cedit";
  home = absoluteEnvironment("USERPROFILE");
#else
  home = absoluteEnvironment("HOME");
#endif
  if (home.empty()) return {};
  return home / (state ? ".local/state" : ".config") / "cedit";
}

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
  return settings;
}

bool Settings::savePreferences(std::string &error) const {
  const Json config = {{"locale", locale}, {"font", font}, {"uiFont", uiFont}, {"fontSize", fontSize},
                        {"wordWrap", wrap}, {"shortcuts", shortcuts},
                        {"interfaceColors", writeColors(interfaceOverrides)},
                        {"syntaxColors", writeColors(syntaxOverrides)}};
  return writeJson(userDirectory(false), "settings.json", config, error);
}

bool Settings::save(std::string &error) const {
  Json recent = Json::array();
  for (const auto &path : recentFiles) recent.push_back(u8(path));
  const Json state = {{"width", width}, {"height", height}, {"treeWidth", treeWidth},
                      {"panelHeight", panelHeight}, {"panelCollapsed", panelCollapsed},
                      {"workspace", u8(workspace)}, {"compilationDirectory", u8(compilationDirectory)},
                      {"recentFiles", std::move(recent)}};
  std::string stateError;
  const bool configOk = savePreferences(error);
  const bool stateOk = writeJson(userDirectory(true), "session.json", state, stateError);
  if (!stateOk) error += (error.empty() ? "" : "\n") + stateError;
  return configOk && stateOk;
}
