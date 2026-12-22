#include "i18n.hpp"

#include <algorithm>
#include <atomic>
#include <map>

namespace {
using Catalog = std::map<std::string_view, const char *>;
const std::vector<UiLocale> locales{{"en_US", "English (US)"}, {"zh_CN", "Chinese (Simplified)"}};
const std::map<std::string_view, Catalog> catalogs{
    {"en_US", {}},
    {"zh_CN", {
#include "i18n_zh_cn.inc"
    }},
};
std::atomic<const Catalog *> active{&catalogs.at("en_US")};
}

const std::vector<UiLocale> &uiLocales() { return locales; }

const char *setUiLocale(std::string_view requested) {
  auto selected = std::find_if(locales.begin(), locales.end(), [requested](const UiLocale &locale) {
    return requested == locale.id && catalogs.count(requested);
  });
  if (selected == locales.end()) selected = locales.begin();
  active = &catalogs.at(selected->id);
  return selected->id;
}

const char *tr(const char *key) {
  const auto *catalog = active.load();
  auto item = catalog->find(key);
  return item == catalog->end() ? key : item->second;
}

std::string message(const char *key, std::initializer_list<std::string_view> arguments) {
  const std::string_view pattern(tr(key));
  std::string result;
  for (size_t i = 0; i < pattern.size(); ++i) {
    if (pattern[i] == '{' && i + 2 < pattern.size() && pattern[i + 2] == '}' &&
        pattern[i + 1] >= '0' && pattern[i + 1] <= '9') {
      const auto index = static_cast<size_t>(pattern[i + 1] - '0');
      if (index < arguments.size()) {
        result += arguments.begin()[index];
        i += 2;
        continue;
      }
    }
    result += pattern[i];
  }
  return result;
}
