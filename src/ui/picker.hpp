#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

struct PickerRow {
  int id;
  std::string label, detail;
  bool enabled = true;
};

// Runs a local modal loop; a loader may supply one replacement set of rows when ready.
std::optional<int> pick(const char *title, std::vector<PickerRow> rows,
                       std::function<std::optional<std::vector<PickerRow>>()> loader = {},
                       bool rankFiles = false);
