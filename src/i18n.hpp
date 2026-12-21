#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

struct UiLocale {
  const char *id;
  const char *label;
};

const std::vector<UiLocale> &uiLocales();
const char *setUiLocale(std::string_view requested);
// English source messages are catalog keys and the fallback. Returned strings have static lifetime.
const char *tr(const char *message);
// Replace {0}, {1}, ... after translation so catalogs can reorder arguments.
std::string message(const char *key, std::initializer_list<std::string_view> arguments);
