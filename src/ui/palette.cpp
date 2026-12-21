#include "palette.hpp"

#include <charconv>
#include <cstdio>

std::uint32_t colorValue(const ColorOverrides &overrides, const ColorSpec &spec) {
  const auto found = overrides.find(spec.id);
  return found == overrides.end() ? spec.rgb : found->second;
}

std::optional<std::uint32_t> parseColor(std::string_view text) {
  if (text.size() != 7 || text.front() != '#') return std::nullopt;
  std::uint32_t rgb = 0;
  const auto end = text.data() + text.size();
  const auto result = std::from_chars(text.data() + 1, end, rgb, 16);
  if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
  return rgb;
}

std::string colorText(std::uint32_t rgb) {
  char text[8];
  std::snprintf(text, sizeof(text), "#%06X", static_cast<unsigned>(rgb));
  return text;
}
