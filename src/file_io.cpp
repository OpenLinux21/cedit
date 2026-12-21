#include "file_io.hpp"
#include "i18n.hpp"
#include <FL/fl_utf8.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <process.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

std::string u8(const fs::path &p) { return p.u8string(); }
fs::path fromU8(const std::string &s) { return fs::u8path(s); }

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

static const size_t MAX_FILE_SIZE = 16u * 1024 * 1024;

bool readFile(const fs::path &path, FileData &out, std::string &err) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) { err = tr("Not a readable regular file"); return false; }
  FILE *f = fl_fopen(u8(path).c_str(), "rb");
  if (!f) { err = std::strerror(errno); return false; }
  std::string data;
  char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
    data.append(buf, n);
    if (data.size() > MAX_FILE_SIZE) { std::fclose(f); err = tr("File exceeds the 16 MB limit"); return false; }
  }
  bool bad = std::ferror(f) != 0;
  std::fclose(f);
  if (bad) { err = tr("Error while reading"); return false; }
  if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) { out.bom = true; data.erase(0, 3); }
  if (data.find('\0') != std::string::npos) { err = tr("File contains NUL bytes (binary or UTF-16); not opened"); return false; }
  if (!validUtf8(data)) { err = tr("File is not valid UTF-8; not opened to avoid corrupting it"); return false; }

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

// Write a temporary file, then atomically replace; the original survives any failure
bool writeFile(const fs::path &path, const std::string &data, std::string &err) {
  std::error_code ec;
  fs::path target = path;
  bool exists = fs::exists(path, ec);
  if (exists) {
    fs::path real = fs::canonical(path, ec); // save through symlinks to the real file
    if (!ec) target = real;
    if (fs::is_directory(target, ec)) { err = tr("Target is a directory"); return false; }
    if (fl_access(u8(target).c_str(), 2) != 0) { err = tr("File is read-only or not writable"); return false; }
  }
  fs::path tmp = target;
#ifdef _WIN32
  tmp += ".tmp-" + std::to_string(_getpid()) + "-" + std::to_string(GetTickCount64());
  const int fd = _wopen(tmp.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                        _S_IREAD | _S_IWRITE);
  FILE *f = fd < 0 ? nullptr : _fdopen(fd, "wb");
  if (!f && fd >= 0) _close(fd);
#else
  auto name = u8(target) + ".tmp-XXXXXX";
  const int fd = mkstemp(name.data());
  tmp = fromU8(name);
  FILE *f = fd < 0 ? nullptr : fdopen(fd, "wb");
  if (!f && fd >= 0) close(fd);
#endif
  if (!f) {
    err = message("Cannot create temporary file: {0}", {std::strerror(errno)});
    if (fd >= 0) fs::remove(tmp, ec);
    return false;
  }
  bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = std::fflush(f) == 0 && ok;
#ifdef _WIN32
  ok = _commit(_fileno(f)) == 0 && ok;
#else
  ok = fsync(fileno(f)) == 0 && ok;
#endif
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
#ifdef _WIN32
  if (!MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    err = message("Cannot replace target file (Windows error {0})", {std::to_string(GetLastError())});
    fs::remove(tmp, ec);
    return false;
  }
#else
  if (std::rename(tmp.c_str(), target.c_str()) != 0) {
    err = message("Cannot replace target file: {0}", {std::strerror(errno)});
    fs::remove(tmp, ec);
    return false;
  }
#endif
  return true;
}
