#pragma once

#include "compilation_index.hpp"

// Worker-thread interface. A session owns one clangd process and its document versions.
class ClangdSession {
public:
  ClangdSession(fs::path root, fs::path compilationDirectory);
  ~ClangdSession();
  void update(SourceSnapshot snapshot, std::optional<CompileCommand> command);
  void findDefinition(const SourceSnapshot &snapshot, int position, unsigned long request);
  void close(int id);
  std::vector<AnalysisResult> poll();
  bool needsPolling() const;

private:
  struct State;
  std::unique_ptr<State> state;
};
