#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "file_io.hpp"

enum class SourceLanguage { None, C, Cpp };
SourceLanguage sourceLanguage(const fs::path &path);

enum class Level { Error, Warning, Note };
struct Diag {
  Level level;
  int line, col; // one-based line and Unicode character column
  fs::path file; // empty means the current document
  std::string message;
  int begin = -1, end = -1; // UTF-8 byte offsets, with an exclusive end
};

struct Symbol {
  std::string name;
  int line, column;
};

struct FoldRegion {
  int header, begin, end; // source offsets; hide [begin, end)
};

struct SourceStructure {
  std::vector<std::pair<int, int>> brackets;
  std::vector<FoldRegion> folds;
  std::vector<Symbol> symbols;
};

struct SourceSnapshot {
  int id;
  unsigned long revision;
  fs::path path;
  SourceLanguage language;
  std::string text;
};

enum class AnalysisStatus { Pending, Ready, ServerUnavailable, TooLarge };
struct DefinitionLocation {
  fs::path file;
  int line, character; // zero-based, in the encoding negotiated with clangd
  bool utf8;
  int documentId = 0;
  unsigned long revision = 0;
};

struct DefinitionResult {
  unsigned long request;
  std::vector<DefinitionLocation> locations;
};

struct AnalysisResult {
  int id;
  unsigned long revision;
  std::string styles; // one style byte per document byte
  std::vector<Diag> diagnostics;
  AnalysisStatus status = AnalysisStatus::Pending;
  bool hasStyles = false;
  SourceStructure structure;
  std::optional<DefinitionResult> definition;
};

// UI-thread interface. The wake callback only signals the UI that results can be drained.
class LanguageAnalysis {
public:
  explicit LanguageAnalysis(std::function<void()> wake);
  ~LanguageAnalysis();
  void workspace(fs::path root, fs::path compilationDirectory, std::string configuration = {});
  void analyze(SourceSnapshot snapshot);
  void findDefinition(SourceSnapshot snapshot, int position, unsigned long request);
  void close(int id);
  std::vector<AnalysisResult> take();
  void stop();

private:
  struct State;
  std::unique_ptr<State> state;
};
