#pragma once

#include "file_io.hpp"

#include <FL/Fl_Group.H>
#include <functional>
#include <vector>

class Fl_Button;

class Breadcrumb : public Fl_Group {
public:
  using Fl_Group::Fl_Group;
  std::function<void(const fs::path &, bool)> activateSegment;

  void path(const fs::path &root, const fs::path &file, std::string name);
  void colors(Fl_Color background, Fl_Color foreground, Fl_Color selection);
  void resize(int x, int y, int w, int h) override;

private:
  fs::path root, file;
  std::string name;
  struct Segment { fs::path path; Fl_Button *button; };
  std::vector<Segment> segments;
  Fl_Color foreground = FL_FOREGROUND_COLOR;
  Fl_Color selection = FL_SELECTION_COLOR;
  void layout();
};
