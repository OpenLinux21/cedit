#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "file_io.hpp"

enum class SourceLanguage { None, C, Cpp };
SourceLanguage sourceLanguage(const fs::path &path);

enum class Level { Error, Warning, Note };
struct Diag {
  Level level;
  int line, col; // one-based line and UTF-8 byte column
  fs::path file; // empty means the current document
  std::string message;
};

struct SourceSnapshot {
  int id;
  unsigned long revision;
  fs::path path;
  SourceLanguage language;
  std::string text;
};

enum class AnalysisStatus { Pending, Ready, ServerUnavailable, TooLarge };
struct AnalysisResult {
  int id;
  unsigned long revision;
  std::string styles; // one style byte per document byte
  std::vector<Diag> diagnostics;
  AnalysisStatus status = AnalysisStatus::Pending;
  bool hasStyles = false;
};

// UI-thread interface. The wake callback only signals the UI that results can be drained.
class LanguageAnalysis {
public:
  explicit LanguageAnalysis(std::function<void()> wake);
  ~LanguageAnalysis();
  void workspace(fs::path root, fs::path compilationDirectory, std::string configuration = {});
  void analyze(SourceSnapshot snapshot);
  void close(int id);
  std::vector<AnalysisResult> take();
  void stop();

private:
  struct State;
  std::unique_ptr<State> state;
};
