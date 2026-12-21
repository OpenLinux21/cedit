#include "highlight.hpp"
#include <algorithm>
#include <set>

void lexC(const std::string &s, std::string &st) {
  static const std::set<std::string> keywords = {
      "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
      "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static",
      "struct", "switch", "typedef", "union", "volatile", "while", "_Alignas", "_Alignof",
      "_Atomic", "_Generic", "_Noreturn", "_Static_assert", "_Thread_local", "alignas",
      "alignof", "static_assert", "thread_local", "true", "false", "nullptr", "typeof", "constexpr"};
  static const std::set<std::string> types = {
      "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "_Bool",
      "bool", "_Complex", "_Imaginary", "FILE", "size_t", "ssize_t", "ptrdiff_t", "wchar_t"};
  auto identStart = [](unsigned char c) { return c == '_' || c >= 0x80 || std::isalpha(c); };
  auto identChar = [&](unsigned char c) { return identStart(c) || std::isdigit(c); };

  const size_t n = s.size();
  st.assign(n, Plain);
  auto paint = [&](size_t a, size_t b, char c) { std::fill(st.begin() + a, st.begin() + b, c); };
  bool lineStart = true, inPP = false, include = false;
  size_t i = 0;
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '\n') {
      if (!(i > 0 && s[i - 1] == '\\')) inPP = include = false;
      lineStart = true;
      ++i;
      continue;
    }
    if (std::isspace(c)) { st[i] = inPP ? Preprocessor : Plain; ++i; continue; }
    if (c == '/' && i + 1 < n && s[i + 1] == '/') {
      size_t e = i;
      while (e < n && !(s[e] == '\n' && s[e - 1] != '\\')) ++e;
      paint(i, e, Comment);
      i = e;
      continue;
    }
    if (c == '/' && i + 1 < n && s[i + 1] == '*') {
      size_t e = s.find("*/", i + 2);
      e = e == std::string::npos ? n : e + 2;
      paint(i, e, Comment);
      i = e;
      continue;
    }
    if (c == '#' && lineStart) {
      size_t e = i + 1;
      while (e < n && (s[e] == ' ' || s[e] == '\t')) ++e;
      size_t w = e;
      while (e < n && identChar(static_cast<unsigned char>(s[e]))) ++e;
      include = s.compare(w, e - w, "include") == 0;
      inPP = true;
      lineStart = false;
      paint(i, e, Preprocessor);
      i = e;
      continue;
    }
    lineStart = false;
    if (include && c == '<') {
      size_t e = i + 1;
      while (e < n && s[e] != '>' && s[e] != '\n') ++e;
      if (e < n && s[e] == '>') ++e;
      paint(i, e, StringLiteral);
      i = e;
      continue;
    }
    size_t q = i; // position of the quote (L u U u8 prefixes allowed)
    if (c == 'L' || c == 'U' || c == 'u') {
      q = i + 1;
      if (c == 'u' && q < n && s[q] == '8') ++q;
      if (!(q < n && (s[q] == '"' || s[q] == '\''))) q = i;
    }
    if (s[q] == '"' || s[q] == '\'') {
      char quote = s[q];
      size_t e = q + 1;
      while (e < n && s[e] != quote && s[e] != '\n') {
        if (s[e] == '\\' && e + 1 < n) ++e;
        ++e;
      }
      if (e < n && s[e] == quote) ++e;
      paint(i, e, quote == '"' ? StringLiteral : CharacterLiteral);
      i = e;
      continue;
    }
    if (std::isdigit(c) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
      bool hex = c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X');
      size_t e = i + 1;
      while (e < n) {
        unsigned char d = static_cast<unsigned char>(s[e]);
        char prev = s[e - 1];
        bool sign = (d == '+' || d == '-') &&
                    (hex ? (prev == 'p' || prev == 'P') : (prev == 'e' || prev == 'E'));
        if (!(std::isalnum(d) || d == '.' || d == '_' || d == '\'' || sign)) break;
        ++e;
      }
      paint(i, e, Number);
      i = e;
      continue;
    }
    if (identStart(c)) {
      size_t e = i + 1;
      while (e < n && identChar(static_cast<unsigned char>(s[e]))) ++e;
      std::string w = s.substr(i, e - i);
      char style = inPP ? Preprocessor : Plain;
      if (keywords.count(w)) style = Keyword;
      else if (types.count(w) || (w.size() > 2 && w.compare(w.size() - 2, 2, "_t") == 0))
        style = BuiltinType;
      paint(i, e, style);
      i = e;
      continue;
    }
    st[i] = inPP ? Preprocessor : std::ispunct(c) ? Punctuation : Plain;
    ++i;
  }
}

