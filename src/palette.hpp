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

inline constexpr std::array<ColorSpec, STYLE_BASE> syntaxColors{{
    {"text", "Plain text", 0x303844},
    {"keyword", "Keywords", 0x383D96},
    {"builtinType", "Built-in types", 0x17616D},
    {"string", "Strings and headers", 0x276339},
    {"character", "Character literals", 0x8B4628},
    {"number", "Numbers", 0x893C7C},
    {"preprocessor", "Preprocessor directives", 0x855313},
    {"comment", "Comments", 0x586752},
    {"function", "Functions and methods", 0x214D83},
    {"type", "User-defined types", 0x006B63},
    {"namespace", "Namespaces", 0x7C4B71},
    {"member", "Fields", 0x7C471F},
    {"enumConstant", "Enum constants", 0x9B3C53},
    {"macro", "Macros", 0x7A4A14},
    {"punctuation", "Operators and punctuation", 0x616574},
}};

enum UiColor {
  WindowBg, EditorBg, GutterBg, TreeBg, TabsBg, ActiveTabBg, MenuBg, ProblemsBg,
  StatusBg, SelectionBg, ErrorBg, WarningBg, UiColorCount
};

inline constexpr std::array<ColorSpec, UiColorCount> interfaceColors{{
    {"window", "Window and splitters", 0xE2E5EA},
    {"editor", "Editor", 0xF5F4F0},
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
