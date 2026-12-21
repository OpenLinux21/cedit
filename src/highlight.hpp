#pragma once
#include <string>

enum SyntaxStyle : char {
  Plain = 'A', Keyword, BuiltinType, StringLiteral, CharacterLiteral, Number,
  Preprocessor, Comment, Function, UserType, Namespace, Member, EnumConstant,
  Macro, Punctuation, EndStyles
};

inline constexpr int STYLE_BASE = EndStyles - Plain, STYLE_COUNT = 3 * STYLE_BASE;
static_assert(Plain + STYLE_COUNT - 1 <= 127, "FLTK style bytes must remain single-byte ASCII");

enum class DiagnosticStyle { Error = 1, Warning = 2 };
constexpr char withDiagnostic(char style, DiagnosticStyle diagnostic) {
  return static_cast<char>(style + STYLE_BASE * static_cast<int>(diagnostic));
}

void lexC(const std::string &text, std::string &styles);
