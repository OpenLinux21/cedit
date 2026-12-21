#pragma once

#include "highlight.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

using ColorOverrides = std::map<std::string, std::uint32_t>;

struct ColorSpec {
  const char *id;
  const char *label;
  std::uint32_t rgb;
};

// Classic Light
inline constexpr std::array<ColorSpec, STYLE_BASE> syntaxColors{{
    {"text", "Plain text", 0x202020},
    {"keyword", "Keywords", 0x0000D0},
    {"builtinType", "Built-in types", 0x008080},
    {"string", "Strings and headers", 0xA31515},
    {"character", "Character literals", 0x9C3F18},
    {"number", "Numbers", 0x098658},
    {"preprocessor", "Preprocessor directives", 0x800080},
    {"comment", "Comments", 0x008000},
    {"function", "Functions and methods", 0x795E26},
    {"type", "User-defined types", 0x008080},
    {"namespace", "Namespaces", 0x533E7C},
    {"member", "Fields", 0x365A7C},
    {"enumConstant", "Enum constants", 0x6A4D9B},
    {"macro", "Macros", 0x6F2493},
    {"punctuation", "Operators and punctuation", 0x494949},
}};

enum UiColor {
  WindowBg, EditorBg, GutterBg, TreeBg, TabsBg, ActiveTabBg, MenuBg, ProblemsBg,
  StatusBg, SelectionBg, ErrorBg, WarningBg, UiColorCount
};

inline constexpr std::array<ColorSpec, UiColorCount> interfaceColors{{
    {"window", "Window and splitters", 0xE2E5EA},
    {"editor", "Editor", 0xFAFAFA},
    {"gutter", "Line numbers", 0xE9E9E5},
    {"tree", "File tree", 0xE9EDF1},
    {"tabs", "Inactive tabs", 0xE1E5EE},
    {"activeTab", "Active tab", 0xF0F1F6},
    {"menu", "Menu bar", 0xDFE4EC},
    {"problems", "Problems panel", 0xEDF0F4},
    {"status", "Status bar", 0xE0E6EB},
    {"selection", "Selection", 0xCDDDF0},
    {"error", "Error line background", 0xF4DBDA},
    {"warning", "Warning line background", 0xF2E6C8},
}};

std::uint32_t colorValue(const ColorOverrides &overrides, const ColorSpec &spec);
std::optional<std::uint32_t> parseColor(std::string_view text);
std::string colorText(std::uint32_t rgb);
