#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace debug::mi {
struct Value {
  std::string text;
  std::vector<std::pair<std::string, Value>> children;
  const Value &operator[](std::string_view name) const;
};

struct Record {
  unsigned token = 0;
  char kind = 0;
  std::string name;
  Value payload;
};

std::optional<Record> parse(std::string_view line);
std::string quote(std::string_view text);
} // namespace debug::mi
