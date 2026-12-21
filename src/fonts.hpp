#pragma once

#include <FL/Enumerations.H>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct FontFamily {
  std::string name;
  std::array<Fl_Font, 4> faces; // regular, bold, italic, bold italic
};

enum class FontRole { Interface, Code };

std::optional<std::vector<std::string>> parseFontList(std::string_view text);
const std::vector<FontFamily> &installedFonts();
const FontFamily &resolveFont(std::string_view list, FontRole role, std::string_view locale);
void installUiFont(const FontFamily &family);
