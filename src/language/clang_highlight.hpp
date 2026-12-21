#pragma once

#include "compilation_index.hpp"

// Keep one hot translation unit on the language worker for incremental edits.
class ClangHighlighter {
public:
  ClangHighlighter();
  ~ClangHighlighter();
  void reset();
  std::string styles(const SourceSnapshot &snapshot, const std::optional<CompileCommand> &command,
                     std::vector<fs::path> &includes, std::vector<Symbol> &symbols);

private:
  struct State;
  std::unique_ptr<State> state;
};
