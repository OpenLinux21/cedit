#include "mi.hpp"

#include <charconv>

namespace debug::mi {
const Value &Value::operator[](std::string_view name) const {
  static const Value missing;
  for (const auto &[key, value] : children)
    if (key == name) return value;
  return missing;
}

namespace {
class Parser {
public:
  explicit Parser(std::string_view input) : input(input) {}

  std::optional<Record> read() {
    Record result;
    const auto kind = input.find_first_not_of("0123456789");
    if (kind == input.npos) return {};
    if (kind) {
      const auto token = std::from_chars(input.data(), input.data() + kind, result.token);
      if (token.ec != std::errc{}) return {};
    }
    input.remove_prefix(kind);
    result.kind = take();
    switch (result.kind) {
      case '~': case '@': case '&':
        return string(result.payload.text) && input.empty() ? std::optional<Record>(std::move(result)) : std::nullopt;
      case '^': case '*': case '+': case '=':
        result.name = word();
        if (peek() == ',') {
          take();
          if (!list(result.payload, '\0', 0)) return {};
        }
        return input.empty() ? std::optional<Record>(std::move(result)) : std::nullopt;
      default: return {};
    }
  }

private:
  std::string_view input;
  char peek() const { return input.empty() ? '\0' : input.front(); }
  char take() {
    if (input.empty()) return '\0';
    const char c = input.front();
    input.remove_prefix(1);
    return c;
  }

  std::string word() {
    const auto count = input.find_first_of("=,]}");
    auto text = input.substr(0, count);
    input.remove_prefix(text.size());
    return std::string(text);
  }

  bool string(std::string &text) {
    if (take() != '"') return false;
    while (!input.empty()) {
      const char c = take();
      if (c == '"') return true;
      if (c != '\\') {
        text.push_back(c);
        continue;
      }
      const char code = take();
      if (code >= '0' && code <= '7') {
        unsigned value = code - '0';
        for (int i = 0; i < 2 && peek() >= '0' && peek() <= '7'; ++i)
          value = 8 * value + (take() - '0');
        text.push_back(static_cast<char>(value));
      } else {
        switch (code) {
          case 'n': text.push_back('\n'); break;
          case 't': text.push_back('\t'); break;
          case 'r': text.push_back('\r'); break;
          case 'b': text.push_back('\b'); break;
          case 'f': text.push_back('\f'); break;
          case 'v': text.push_back('\v'); break;
          case 'a': text.push_back('\a'); break;
          case '\0': return false;
          default: text.push_back(code); break;
        }
      }
    }
    return false;
  }

  bool list(Value &value, char closing, unsigned depth) {
    if (depth > 32) return false;
    while (peek() != closing) {
      if (input.empty()) return false;
      std::string key;
      if (peek() != '{' && peek() != '[' && peek() != '"') {
        key = word();
        if (take() != '=') return false;
      }
      Value item;
      if (peek() == '{' || peek() == '[') {
        const char end = take() == '{' ? '}' : ']';
        if (!list(item, end, depth + 1)) return false;
      } else if (!string(item.text)) return false;
      value.children.emplace_back(std::move(key), std::move(item));
      if (peek() == closing) break;
      if (take() != ',') return false;
    }
    if (closing) take();
    return true;
  }
};
} // namespace

std::optional<Record> parse(std::string_view line) {
  if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
  return Parser(line).read();
}

std::string quote(std::string_view text) {
  std::string escaped{"\""};
  for (unsigned char c : text) {
    if (c == '"' || c == '\\') {
      escaped.push_back('\\');
      escaped.push_back(static_cast<char>(c));
    } else if (c < ' ' || c == 127) {
      escaped.push_back('\\');
      escaped.push_back('0' + (c >> 6));
      escaped.push_back('0' + ((c >> 3) & 7));
      escaped.push_back('0' + (c & 7));
    } else {
      escaped.push_back(static_cast<char>(c));
    }
  }
  return escaped + '"';
}
} // namespace debug::mi
