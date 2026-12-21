#include "highlight.hpp"
#include "clang_highlight.hpp"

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

struct ClangHighlighter::State {
  CXIndex index = nullptr;
  CXTranslationUnit tu = nullptr;
  int document = 0;
  std::string name;
  std::optional<CompileCommand> command;

  ~State() {
    reset();
    if (index) clang_disposeIndex(index);
  }

  void reset() {
    if (tu) clang_disposeTranslationUnit(tu);
    tu = nullptr;
    command.reset();
  }
};

ClangHighlighter::ClangHighlighter() : state(std::make_unique<State>()) {}
ClangHighlighter::~ClangHighlighter() = default;
void ClangHighlighter::reset() { state->reset(); }

std::string ClangHighlighter::styles(const SourceSnapshot &snapshot,
                                      const std::optional<CompileCommand> &command,
                                      std::vector<fs::path> &includes, std::vector<Symbol> &symbols) {
  auto &cache = *state;
  if (!cache.index) cache.index = clang_createIndex(1, 0);
  const bool cpp = snapshot.language == SourceLanguage::Cpp;
  const auto name = command ? u8(snapshot.path) : cpp ? "buffer.cpp" : "buffer.c";
  CXUnsavedFile unsaved{name.c_str(), snapshot.text.data(), static_cast<unsigned long>(snapshot.text.size())};
  // Parse bodies so references and local types get the same coloring as declarations.
  const auto flags = CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_KeepGoing;
  std::string styles;
  // Keep the fallback lexer's distinctions for header names and directives.
  lexC(snapshot.text, styles);
  if (cache.tu && (cache.document != snapshot.id || cache.name != name || !(cache.command == command) ||
      clang_reparseTranslationUnit(cache.tu, 1, &unsaved, clang_defaultReparseOptions(cache.tu)) != 0))
    cache.reset();

  if (!cache.tu && command) {
    const auto cwd = "-working-directory=" + u8(command->directory);
    std::vector<const char *> args{command->arguments.front().c_str(), cwd.c_str()};
    for (size_t i = 1; i < command->arguments.size(); ++i)
      args.push_back(command->arguments[i].c_str());
    if (clang_parseTranslationUnit2FullArgv(cache.index, nullptr, args.data(), static_cast<int>(args.size()),
                                           &unsaved, 1, flags | CXTranslationUnit_PrecompiledPreamble,
                                           &cache.tu) != CXError_Success)
      return this->styles(snapshot, std::nullopt, includes, symbols);
  }
  if (!cache.tu) {
    const char *args[] = {"-x", cpp ? "c++" : "c", cpp ? "-std=c++20" : "-std=c17",
                          "-nostdinc", "-ferror-limit=1"};
    if (clang_parseTranslationUnit2(cache.index, name.c_str(), args, 5, &unsaved, 1,
                                   flags | CXTranslationUnit_SingleFileParse, &cache.tu) != CXError_Success)
      return styles;
  }
  cache.document = snapshot.id;
  cache.name = name;
  cache.command = command;
  const auto tu = cache.tu;
  if (command) {
    struct InclusionContext {
      const fs::path &directory;
      std::vector<fs::path> &files;
    } context{command->directory, includes};
    clang_getInclusions(tu, [](CXFile file, CXSourceLocation *stack, unsigned depth, CXClientData data) {
      if (!depth) return;
      auto name = clang_getFileName(file);
      auto &target = *static_cast<InclusionContext *>(data);
      if (const char *path = clang_getCString(name); path && target.files.size() < 2048 &&
          !clang_Location_isInSystemHeader(stack[0]))
        target.files.push_back((target.directory / fromU8(path)).lexically_normal());
      clang_disposeString(name);
    }, &context);
  }

  CXFile file = clang_getFile(tu, name.c_str());
  if (file) {
    clang_visitChildren(clang_getTranslationUnitCursor(tu),
        [](CXCursor cursor, CXCursor, CXClientData data) {
          const auto location = clang_getCursorLocation(cursor);
          if (!clang_Location_isFromMainFile(location)) return CXChildVisit_Continue;
          auto &result = *static_cast<std::vector<Symbol> *>(data);
          if (result.size() >= 5000) return CXChildVisit_Break;
          const auto style = identifierStyle(cursor);
          if (clang_isDeclaration(clang_getCursorKind(cursor)) &&
              (style == Function || style == UserType || style == Namespace || style == EnumConstant)) {
            unsigned line = 0, column = 0;
            clang_getFileLocation(location, nullptr, &line, &column, nullptr);
            const auto spelling = clang_getCursorSpelling(cursor);
            if (const char *name = clang_getCString(spelling); name && *name)
              result.push_back({name, static_cast<int>(line), static_cast<int>(column)});
            clang_disposeString(spelling);
          }
          return style == Function ? CXChildVisit_Continue : CXChildVisit_Recurse;
        }, &symbols);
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
  return styles;
}
