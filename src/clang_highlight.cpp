#include "highlight.hpp"
#include "language.hpp"

#include <clang-c/Index.h>

#include <algorithm>
#include <string_view>

std::string clangStyles(const SourceSnapshot &snapshot, CXIndex index) {
  const bool cpp = snapshot.language == SourceLanguage::Cpp;
  const char *name = cpp ? "buffer.cpp" : "buffer.c";
  const char *args[] = {"-x", cpp ? "c++" : "c", cpp ? "-std=c++20" : "-std=c17",
                        "-nostdinc", "-ferror-limit=1"};
  CXUnsavedFile unsaved{name, snapshot.text.data(), static_cast<unsigned long>(snapshot.text.size())};
  CXTranslationUnit tu = nullptr;
  auto flags = CXTranslationUnit_SingleFileParse | CXTranslationUnit_SkipFunctionBodies |
               CXTranslationUnit_KeepGoing;
  std::string styles;
  // Keep the instant lexer's finer distinctions for tokens such as strings and directives.
  lexC(snapshot.text, styles);
  if (clang_parseTranslationUnit2(index, name, args, 5, &unsaved, 1, flags, &tu) != CXError_Success)
    return styles;

  CXFile file = clang_getFile(tu, name);
  if (file) {
    auto range = clang_getRange(clang_getLocationForOffset(tu, file, 0),
                                clang_getLocationForOffset(tu, file, static_cast<unsigned>(styles.size())));
    CXToken *tokens = nullptr;
    unsigned count = 0;
    clang_tokenize(tu, range, &tokens, &count);
    for (unsigned i = 0; i < count; ++i) {
      auto extent = clang_getTokenExtent(tu, tokens[i]);
      unsigned begin = 0, end = 0;
      clang_getFileLocation(clang_getRangeStart(extent), nullptr, nullptr, nullptr, &begin);
      clang_getFileLocation(clang_getRangeEnd(extent), nullptr, nullptr, nullptr, &end);
      if (begin >= end || end > styles.size()) continue;
      char style;
      switch (clang_getTokenKind(tokens[i])) {
        case CXToken_Keyword: style = styles[begin] == 'C' ? 'C' : 'B'; break;
        case CXToken_Comment: style = 'H'; break;
        case CXToken_Literal: {
          std::string_view text(snapshot.text.data() + begin, end - begin);
          style = text.find('"') != text.npos ? 'D' : text.find('\'') != text.npos &&
                  (text.front() < '0' || text.front() > '9') ? 'E' : 'F';
          break;
        }
        case CXToken_Identifier:
          if (styles[begin] != 'B' && styles[begin] != 'C') continue;
          style = 'A'; // old lexer may color this word as a C keyword in the wrong language
          break;
        default: continue;
      }
      if (styles[begin] != 'G') std::fill(styles.begin() + begin, styles.begin() + end, style);
    }
    clang_disposeTokens(tu, tokens, count);
  }
  clang_disposeTranslationUnit(tu);
  return styles;
}
