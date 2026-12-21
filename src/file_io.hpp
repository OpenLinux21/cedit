#pragma once
#include <filesystem>
#include <string>

namespace fs = std::filesystem;
std::string u8(const fs::path &path);
fs::path fromU8(const std::string &text);
std::string lowerAscii(std::string text);
std::string escLabel(const std::string &text);
bool samePath(const fs::path &a, const fs::path &b);
bool isCFile(const fs::path &path);
struct FileData {
  std::string text;  // in-memory content (pure CRLF files are converted to LF)
  bool bom = false;
  bool crlf = false; // every line ends with CRLF; restored on save
  bool mixed = false;// mixed line endings; kept as they are
};

bool readFile(const fs::path &path, FileData &out, std::string &error);
bool writeFile(const fs::path &path, const std::string &data, std::string &error);
