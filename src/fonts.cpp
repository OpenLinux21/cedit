#include "fonts.hpp"

#include "file_io.hpp"

#include <FL/Fl.H>

#include <algorithm>

namespace {
constexpr std::string_view whitespace = " \t\r\n\f\v";

std::string_view trim(std::string_view text) {
  const auto first = text.find_first_not_of(whitespace);
  if (first == text.npos) return {};
  return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}
}

std::optional<std::vector<std::string>> parseFontList(std::string_view text) {
  std::vector<std::string> families;
  text = trim(text);
  while (!text.empty()) {
    std::string name;
    if (text.front() == '\'' || text.front() == '"') {
      const auto quote = text.front();
      text.remove_prefix(1);
      bool closed = false;
      while (!text.empty()) {
        auto ch = text.front();
        text.remove_prefix(1);
        if (ch == quote) {
          closed = true;
          break;
        }
        if (ch == '\\' && !text.empty() && (text.front() == quote || text.front() == '\\')) {
          ch = text.front();
          text.remove_prefix(1);
        }
        name += ch;
      }
      if (!closed) return std::nullopt;
      text = trim(text);
    } else {
      const auto end = text.find(',');
      name = trim(text.substr(0, end));
      text.remove_prefix(std::min(end, text.size()));
    }
    if (name.empty()) return std::nullopt;
    families.push_back(std::move(name));
    if (text.empty()) break;
    if (text.front() != ',') return std::nullopt;
    text = trim(text.substr(1));
    if (text.empty()) return std::nullopt;
  }
  return families;
}

const std::vector<FontFamily> &installedFonts() {
  static const auto families = [] {
    const Fl_Font count = Fl::set_fonts("*");
    // Keep the original generic sans faces available after assigning the UI font.
    for (Fl_Font index = 0; index < 4; ++index)
      Fl::set_font(count + index, FL_HELVETICA + index);
    const auto stableFace = [count](Fl_Font id) {
      return id < 4 ? count + id : id;
    };

    std::vector<FontFamily> list;
    for (Fl_Font i = 0; i < count; ++i) {
      int attr = 0;
      const auto *label = Fl::get_font_name(i, &attr);
      if (attr != 0 || !label || !*label) continue;
      const std::string name = label;
      FontFamily family{name, {stableFace(i), stableFace(i), stableFace(i), stableFace(i)}};
      const auto prefix = name + " ";
      for (Fl_Font j = i + 1; j < count; ++j) {
        const auto *variant = Fl::get_font_name(j, &attr);
        if (attr == 0 || !variant || std::string_view(variant).substr(0, prefix.size()) != prefix) break;
        family.faces[attr] = stableFace(j);
      }
      list.push_back(std::move(family));
    }
    return list;
  }();
  return families;
}

const FontFamily &resolveFont(std::string_view list, FontRole role, std::string_view locale) {
  const auto &fonts = installedFonts();
  const auto &sans = fonts.front();
  const auto builtin = [&](Fl_Font id) -> const FontFamily * {
    const auto face = std::find_if(fonts.begin(), fonts.end(), [id](const FontFamily &family) {
      return family.faces[0] == id;
    });
    return face == fonts.end() ? &sans : &*face;
  };
  const auto find = [&](std::string name) -> const FontFamily * {
    name = lowerAscii(std::move(name));
    if (name == "sans-serif" || name == "system-ui") return &sans;
    if (name == "monospace") return builtin(FL_COURIER);
    if (name == "serif") return builtin(FL_TIMES);
    const auto found = std::find_if(fonts.begin(), fonts.end(), [&](const FontFamily &family) {
      return lowerAscii(family.name) == name;
    });
    return found == fonts.end() ? nullptr : &*found;
  };
  if (const auto names = parseFontList(list))
    for (const auto &name : *names)
      if (const auto *family = find(name)) return *family;
  // Older settings stored raw family names, which can themselves contain commas.
  if (!list.empty())
    if (const auto *family = find(std::string(list))) return *family;
  if (role == FontRole::Code) {
    if (const auto *family = find("Noto Sans Mono")) return *family;
    return *builtin(FL_COURIER);
  }
  if (locale == "zh_CN")
    if (const auto *family = find("Noto Sans CJK SC")) return *family;
  if (const auto *family = find("Noto Sans")) return *family;
  return sans;
}

void installUiFont(const FontFamily &family) {
  for (Fl_Font index = 0; index < 4; ++index)
    Fl::set_font(FL_HELVETICA + index, family.faces[index]);
}
