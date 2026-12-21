#pragma once

#include "language.hpp"

#include <FL/Fl_Text_Buffer.H>

class Editor;
class Fl_Group;

struct Doc {
  int id = 0;
  fs::path path; // empty until first saved
  std::string untitled;
  SourceLanguage untitledLanguage = SourceLanguage::C;
  Fl_Text_Buffer *text = nullptr, *style = nullptr;
  Fl_Group *page = nullptr;
  Editor *editor = nullptr;
  std::string saved;
  bool bom = false, crlf = false, mixed = false, modified = false;
  int lineCount = 1;
  unsigned long rev = 1, checkedRev = 0;
  std::string baseStyles;
  SourceStructure structure;
  unsigned long structureRev = 0;
  std::vector<Diag> diags;
  AnalysisStatus analysisStatus = AnalysisStatus::Pending;
  fs::file_time_type mtime{};

  std::string name() const { return path.empty() ? untitled : u8(path.filename()); }
  SourceLanguage language() const { return path.empty() ? untitledLanguage : sourceLanguage(path); }
  std::string content() const;
  SourceSnapshot snapshot() const;
};
