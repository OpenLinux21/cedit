#include "workspace_search.hpp"

#include <algorithm>
#include <string_view>

namespace workspace_files {
namespace {
std::string preview(std::string_view line, size_t column) {
  size_t first = column > 40 ? column - 40 : 0;
  size_t last = std::min(first + 160, line.size());
  const auto continuation = [&](size_t at) {
    return at < line.size() && (static_cast<unsigned char>(line[at]) & 0xc0) == 0x80;
  };
  while (continuation(first)) ++first;
  while (continuation(last)) --last;
  std::string result(line.substr(first, last - first));
  std::replace_if(result.begin(), result.end(), [](unsigned char ch) { return ch < 32; }, ' ');
  if (first) result.insert(0, "…");
  if (last < line.size()) result += "…";
  return result;
}
}

TextSearch searchFiles(const fs::path &root, const FileIndex &index, const std::string &text,
                       std::string pathFilter, const std::atomic<bool> &cancel) {
  TextSearch result{{}, index.incomplete};
  if (text.empty() || text.find('\n') != text.npos) return result;
  pathFilter = lowerAscii(std::move(pathFilter));
  constexpr size_t limit = 500; // same as the number of rows shown by the picker
  for (const auto &file : index.paths) {
    if (cancel) break;
    if (!pathFilter.empty() && lowerAscii(u8(relativeTo(file, root))).find(pathFilter) == std::string::npos)
      continue;
    std::error_code status;
    const auto entry = fs::symlink_status(file, status);
    if (status) result.incomplete = true;
    if (!fs::is_regular_file(entry)) continue;
    if (fs::file_size(file, status) > MAX_FILE_SIZE || status) {
      result.incomplete = true;
      continue;
    }
    FileData data;
    std::string error;
    FileReadIssue issue;
    if (!readFile(file, data, error, &issue)) {
      if (issue != FileReadIssue::UnsupportedEncoding) result.incomplete = true;
      continue;
    }
    size_t start = 0;
    for (int line = 1; start < data.text.size() && !cancel; ++line) {
      const auto end = data.text.find('\n', start);
      auto content = std::string_view(data.text).substr(start, end == data.text.npos ? end : end - start);
      if (content.ends_with('\r')) content.remove_suffix(1);
      for (size_t column = content.find(text); column != content.npos && !cancel;
           column = content.find(text, column + 1)) {
        if (result.matches.size() == limit) {
          result.incomplete = true;
          return result;
        }
        result.matches.push_back({file, line, static_cast<int>(column) + 1, preview(content, column)});
      }
      if (end == data.text.npos) break;
      start = end + 1;
    }
  }
  result.incomplete |= cancel.load();
  return result;
}
}
