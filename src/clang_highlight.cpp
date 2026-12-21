#include "highlight.hpp"
#include "language.hpp"

#include <clang-c/Index.h>

#include <algorithm>
#include <string_view>
#include <vector>

namespace {
SyntaxStyle identifierStyle(CXCursor cursor) {
  auto kind = clang_getCursorKind(cursor);
  if (kind == CXCursor_MacroDefinition || kind == CXCursor_MacroExpansion) return Macro;
  const auto referenced = clang_getCursorReferenced(cursor);
  if (!clang_Cursor_isNull(referenced)) kind = clang_getCursorKind(referenced);
  switch (kind) {
    case CXCursor_FunctionDecl:
    case CXCursor_FunctionTemplate:
    case CXCursor_CXXMethod:
    case CXCursor_Constructor:
    case CXCursor_Destructor: return Function;
    case CXCursor_StructDecl:
    case CXCursor_UnionDecl:
    case CXCursor_ClassDecl:
    case CXCursor_EnumDecl:
    case CXCursor_ClassTemplate:
    case CXCursor_ClassTemplatePartialSpecialization:
    case CXCursor_TemplateTypeParameter:
    case CXCursor_TypedefDecl:
    case CXCursor_TypeAliasDecl: return UserType;
    case CXCursor_Namespace:
    case CXCursor_NamespaceAlias: return Namespace;
    case CXCursor_FieldDecl: return Member;
    case CXCursor_EnumConstantDecl: return EnumConstant;
    default: return Plain;
  }
}
}

std::string clangStyles(const SourceSnapshot &snapshot, CXIndex index) {
  const bool cpp = snapshot.language == SourceLanguage::Cpp;
  const char *name = cpp ? "buffer.cpp" : "buffer.c";
  const char *args[] = {"-x", cpp ? "c++" : "c", cpp ? "-std=c++20" : "-std=c17",
                        "-nostdinc", "-ferror-limit=1"};
  CXUnsavedFile unsaved{name, snapshot.text.data(), static_cast<unsigned long>(snapshot.text.size())};
  CXTranslationUnit tu = nullptr;
  // Parse bodies so references and local types get the same coloring as declarations.
  auto flags = CXTranslationUnit_SingleFileParse | CXTranslationUnit_DetailedPreprocessingRecord |
               CXTranslationUnit_KeepGoing;
  std::string styles;
  // Keep the fallback lexer's distinctions for header names and directives.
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
    std::vector<CXCursor> cursors(count);
    if (count) clang_annotateTokens(tu, tokens, count, cursors.data());
    for (unsigned i = 0; i < count; ++i) {
      auto extent = clang_getTokenExtent(tu, tokens[i]);
      unsigned begin = 0, end = 0;
      clang_getFileLocation(clang_getRangeStart(extent), nullptr, nullptr, nullptr, &begin);
      clang_getFileLocation(clang_getRangeEnd(extent), nullptr, nullptr, nullptr, &end);
      if (begin >= end || end > styles.size()) continue;
      const auto fallback = styles[begin];
      char style;
      switch (clang_getTokenKind(tokens[i])) {
        case CXToken_Keyword: style = fallback == BuiltinType ? BuiltinType : Keyword; break;
        case CXToken_Comment: style = Comment; break;
        case CXToken_Literal: {
          std::string_view text(snapshot.text.data() + begin, end - begin);
          const auto quote = text.find_first_of("\"'");
          style = quote == text.npos || (text.front() >= '0' && text.front() <= '9') ||
                  text.front() == '.' ? Number :
                  text[quote] == '"' ? StringLiteral : CharacterLiteral;
          break;
        }
        case CXToken_Identifier:
          style = identifierStyle(cursors[i]);
          break;
        case CXToken_Punctuation:
          if (fallback == StringLiteral || fallback == CharacterLiteral) continue;
          style = Punctuation;
          break;
        default: continue;
      }
      if (fallback == Preprocessor && style != Macro) continue;
      // libclang can split an angle-bracket include into several non-literal tokens.
      if (fallback == StringLiteral && style != StringLiteral) continue;
      std::fill(styles.begin() + begin, styles.begin() + end, style);
    }
    clang_disposeTokens(tu, tokens, count);
  }
  clang_disposeTranslationUnit(tu);
  return styles;
}
