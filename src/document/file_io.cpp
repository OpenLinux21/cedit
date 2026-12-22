#include "file_io.hpp"
#include "i18n.hpp"
#include "native_files.hpp"
#include <FL/fl_utf8.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

std::string u8(const fs::path &p) {
  const auto bytes = p.u8string();
  return {bytes.begin(), bytes.end()};
}
fs::path fromU8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string lowerAscii(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}

// FLTK treats '@' in a label as a symbol prefix; write it as "@@"
std::string escLabel(const std::string &s) {
  std::string r;
  for (char c : s) {
    r += c;
    if (c == '@') r += '@';
  }
  return r;
}

static bool validUtf8(const std::string &s) {
  size_t i = 0, n = s.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    int len;
    uint32_t cp, min;
    if (c < 0x80) { ++i; continue; }
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; min = 0x10000; }
    else return false;
    if (i + static_cast<size_t>(len) > n) return false;
    for (int k = 1; k < len; ++k) {
      unsigned char d = static_cast<unsigned char>(s[i + k]);
      if ((d & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (d & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += static_cast<size_t>(len);
  }
  return true;
}

bool samePath(const fs::path &a, const fs::path &b) {
  std::error_code ec;
  if (fs::equivalent(a, b, ec)) return true;
  return fs::absolute(a, ec).lexically_normal() == fs::absolute(b, ec).lexically_normal();
}

bool readFile(const fs::path &path, FileData &out, std::string &err, FileReadIssue *issue) {
  std::error_code ec;
  if (issue) *issue = FileReadIssue::Unavailable;
  if (!fs::is_regular_file(path, ec)) { err = tr("Not a readable regular file"); return false; }
  FILE *f = fl_fopen(u8(path).c_str(), "rb");
  if (!f) { err = std::strerror(errno); return false; }
  std::string data;
  char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
    data.append(buf, n);
    if (data.size() > MAX_FILE_SIZE) {
      std::fclose(f);
      if (issue) *issue = FileReadIssue::TooLarge;
      err = tr("File exceeds the 16 MB limit");
      return false;
    }
  }
  bool bad = std::ferror(f) != 0;
  std::fclose(f);
  if (bad) { err = tr("Error while reading"); return false; }
  if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) { out.bom = true; data.erase(0, 3); }
  if (data.find('\0') != std::string::npos) {
    if (issue) *issue = FileReadIssue::UnsupportedEncoding;
    err = tr("File contains NUL bytes (binary or UTF-16); not opened");
    return false;
  }
  if (!validUtf8(data)) {
    if (issue) *issue = FileReadIssue::UnsupportedEncoding;
    err = tr("File is not valid UTF-8; not opened to avoid corrupting it");
    return false;
  }

  size_t lf = 0, crlf = 0;
  for (size_t i = 0; i < data.size(); ++i)
    if (data[i] == '\n') {
      ++lf;
      if (i > 0 && data[i - 1] == '\r') ++crlf;
    }
  if (crlf > 0 && crlf == lf) {
    out.crlf = true;
    std::string t;
    t.reserve(data.size());
    for (size_t i = 0; i < data.size(); ++i) {
      if (data[i] == '\r' && i + 1 < data.size() && data[i + 1] == '\n') continue;
      t += data[i];
    }
    data.swap(t);
  } else if (crlf > 0) {
    out.mixed = true;
  }
  out.text.swap(data);
  return true;
}

// Write a temporary file, then atomically replace the resolved target.
bool writeFile(const fs::path &path, const std::string &data, std::string &err,
               std::optional<fs::file_time_type> expected) {
  std::error_code ec;
  fs::path target = path;
  const auto entry = fs::symlink_status(path, ec);
  if (ec && ec != std::errc::no_such_file_or_directory) {
    err = ec.message();
    return false;
  }
  const bool exists = fs::exists(entry);
  if (exists) {
    // A dangling link is an existing entry, even though its target is absent.
    // Never fall back to replacing the link itself when resolution fails.
    target = fs::canonical(path, ec);
    if (ec) { err = message("Cannot resolve save target: {0}", {ec.message()}); return false; }
    const auto status = fs::status(target, ec);
    if (ec) { err = ec.message(); return false; }
    if (fs::is_directory(status)) { err = tr("Target is a directory"); return false; }
    if (!fs::is_regular_file(status)) { err = tr("Target is not a regular file"); return false; }
    if (fl_access(u8(target).c_str(), 2) != 0) { err = tr("File is read-only or not writable"); return false; }
  }
  const auto stillExpected = [&] {
    if (!expected) return true;
    std::error_code status;
    const auto resolved = fs::canonical(path, status);
    if (!status && resolved == target) {
      const auto current = fs::last_write_time(resolved, status);
      if (!status && current == *expected) return true;
    }
    err = tr("The file changed again while saving. Try saving again or use Save As.");
    return false;
  };
  if (!stillExpected()) return false;
  fs::path tmp;
  FILE *f = openTemporaryFile(target, tmp);
  if (!f) {
    err = message("Cannot create temporary file: {0}", {std::strerror(errno)});
    if (!tmp.empty()) fs::remove(tmp, ec);
    return false;
  }
  bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = std::fflush(f) == 0 && ok;
  ok = syncFile(f) && ok;
  int saved = errno;
  ok = std::fclose(f) == 0 && ok;
  if (!ok) {
    err = message("Write failed: {0}", {std::strerror(saved ? saved : errno)});
    fs::remove(tmp, ec);
    return false;
  }
  if (exists) {
    fs::file_status st = fs::status(target, ec);
    if (!ec) fs::permissions(tmp, st.permissions(), ec);
  }
  if (!stillExpected() || !replaceFile(tmp, target, err)) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}
