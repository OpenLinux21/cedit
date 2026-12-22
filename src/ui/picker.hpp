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

struct PickerResults {
  std::vector<PickerRow> rows;
  std::string notice;
};

// Runs a local modal loop; a loader may supply one replacement set of rows when ready.
std::optional<int> pick(const char *title, std::vector<PickerRow> rows,
                        std::function<std::optional<PickerResults>()> loader = {},
                        bool rankFiles = false, std::string notice = {}, const char *loadingLabel = nullptr);
