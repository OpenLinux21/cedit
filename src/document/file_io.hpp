#pragma once
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

namespace fs = std::filesystem;
std::string u8(const fs::path &path);
fs::path fromU8(const std::string &text);
std::string lowerAscii(std::string text);
std::string escLabel(const std::string &text);
bool samePath(const fs::path &a, const fs::path &b);
inline constexpr std::size_t MAX_FILE_SIZE = 16u * 1024 * 1024;

struct FileData {
  std::string text;  // in-memory content (pure CRLF files are converted to LF)
  bool bom = false;
  bool crlf = false; // every line ends with CRLF; restored on save
  bool mixed = false;// mixed line endings; kept as they are
};

enum class FileReadIssue { Unavailable, UnsupportedEncoding, TooLarge };
bool readFile(const fs::path &path, FileData &out, std::string &error, FileReadIssue *issue = nullptr);
bool writeFile(const fs::path &path, const std::string &data, std::string &error,
               std::optional<fs::file_time_type> expected = {});
