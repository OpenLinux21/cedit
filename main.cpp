// cedit - a lightweight C editor built on FLTK 1.4 (single file, Linux / Windows)
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Editor.H>
#include <FL/Fl_Tree.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <FL/fl_utf8.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// ============================================================ Utilities
static std::string u8(const fs::path &p) { return p.u8string(); }
static fs::path fromU8(const std::string &s) { return fs::u8path(s); }

static std::string lowerAscii(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}

// FLTK treats '@' in a label as a symbol prefix; write it as "@@"
static std::string escLabel(const std::string &s) {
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

static bool samePath(const fs::path &a, const fs::path &b) {
  std::error_code ec;
  if (fs::equivalent(a, b, ec)) return true;
  return fs::absolute(a, ec).lexically_normal() == fs::absolute(b, ec).lexically_normal();
}

static bool isCFile(const fs::path &p) {
  if (p.empty()) return true; // untitled files count as C
  std::string e = lowerAscii(u8(p.extension()));
  return e == ".c" || e == ".h";
}

// ============================================================ File I/O
struct FileData {
  std::string text;  // in-memory content (pure CRLF files are converted to LF)
  bool bom = false;
  bool crlf = false; // every line ends with CRLF; restored on save
  bool mixed = false;// mixed line endings; kept as they are
};

static const size_t MAX_FILE_SIZE = 16u * 1024 * 1024;

static bool readFile(const fs::path &path, FileData &out, std::string &err) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) { err = "Not a readable regular file"; return false; }
  FILE *f = fl_fopen(u8(path).c_str(), "rb");
  if (!f) { err = std::strerror(errno); return false; }
  std::string data;
  char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
    data.append(buf, n);
    if (data.size() > MAX_FILE_SIZE) { std::fclose(f); err = "File exceeds the 16 MB limit"; return false; }
  }
  bool bad = std::ferror(f) != 0;
  std::fclose(f);
  if (bad) { err = "Error while reading"; return false; }
  if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) { out.bom = true; data.erase(0, 3); }
  if (data.find('\0') != std::string::npos) { err = "File contains NUL bytes (binary or UTF-16); not opened"; return false; }
  if (!validUtf8(data)) { err = "File is not valid UTF-8; not opened to avoid corrupting it"; return false; }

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
static bool writeFile(const fs::path &path, const std::string &data, std::string &err) {
  std::error_code ec;
  fs::path target = path;
  bool exists = fs::exists(path, ec);
  if (exists) {
    fs::path real = fs::canonical(path, ec); // save through symlinks to the real file
    if (!ec) target = real;
    if (fs::is_directory(target, ec)) { err = "Target is a directory"; return false; }
    if (fl_access(u8(target).c_str(), 2) != 0) { err = "File is read-only or not writable"; return false; }
  }
  fs::path tmp = target;
#ifdef _WIN32
  tmp += ".tmp-" + std::to_string(_getpid());
#else
  tmp += ".tmp-" + std::to_string(getpid());
#endif
  FILE *f = fl_fopen(u8(tmp).c_str(), "wb");
  if (!f) { err = std::string("Cannot create temporary file: ") + std::strerror(errno); return false; }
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
    err = std::string("Write failed: ") + std::strerror(saved ? saved : errno);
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
    err = "Cannot replace target file (Windows error " + std::to_string(GetLastError()) + ")";
    fs::remove(tmp, ec);
    return false;
  }
#else
  if (std::rename(tmp.c_str(), target.c_str()) != 0) {
    err = std::string("Cannot replace target file: ") + std::strerror(errno);
    fs::remove(tmp, ec);
    return false;
  }
#endif
  return true;
}

// ============================================================ Child processes
struct ProcResult {
  bool started = false;
  bool cancelled = false;
  bool timedOut = false;
  int exitCode = -1;
  std::string output; // child's standard error
};

static const int PROC_TIMEOUT_SEC = 20;

static fs::path findProgram(const std::string &name) {
  const char *env = fl_getenv("PATH");
  if (!env) return {};
#ifdef _WIN32
  const char sep = ';';
  const std::string file = name + ".exe";
#else
  const char sep = ':';
  const std::string file = name;
#endif
  std::stringstream ss(env);
  std::string dir;
  while (std::getline(ss, dir, sep)) {
    if (dir.empty()) continue;
    std::error_code ec;
    fs::path p = fromU8(dir) / file;
#ifdef _WIN32
    const int mode = 0; // Windows: existence check only
#else
    const int mode = X_OK;
#endif
    if (fs::is_regular_file(p, ec) && fl_access(u8(p).c_str(), mode) == 0)
      return fs::absolute(p, ec);
  }
  return {};
}

#ifdef _WIN32
static std::wstring widen(const std::string &s, UINT cp = CP_UTF8) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}
static std::string narrow(const std::wstring &w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
  return s;
}

// All arguments are fixed compiler options, so plain quoting is enough
static ProcResult runProcess(const fs::path &exe, const std::vector<std::string> &args,
                             const std::string &input, const fs::path &cwd,
                             const std::function<bool()> &stale) {
  ProcResult r;
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inR = nullptr, inW = nullptr, errR = nullptr, errW = nullptr;
  if (!CreatePipe(&inR, &inW, &sa, 0)) return r;
  if (!CreatePipe(&errR, &errW, &sa, 0)) { CloseHandle(inR); CloseHandle(inW); return r; }
  SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);
  HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

  std::wstring cmd = L"\"" + exe.wstring() + L"\"";
  for (const auto &a : args) cmd += L" \"" + widen(a) + L"\"";

  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = inR;
  si.hStdOutput = nul;
  si.hStdError = errW;
  PROCESS_INFORMATION pi{};
  // The job also kills grandchildren such as cc1 on cancel
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);

  BOOL ok = CreateProcessW(exe.wstring().c_str(), &cmd[0], nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                           cwd.wstring().c_str(), &si, &pi);
  CloseHandle(inR);
  CloseHandle(errW);
  if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
  if (!ok) {
    CloseHandle(inW);
    CloseHandle(errR);
    CloseHandle(job);
    return r;
  }
  r.started = true;
  AssignProcessToJobObject(job, pi.hProcess);
  ResumeThread(pi.hThread);

  std::thread writer([&input, inW] {
    size_t off = 0;
    while (off < input.size()) {
      DWORD n = 0;
      DWORD chunk = (DWORD)std::min<size_t>(input.size() - off, 4096);
      if (!WriteFile(inW, input.data() + off, chunk, &n, nullptr) || n == 0) break;
      off += n;
    }
    CloseHandle(inW);
  });

  auto begin = std::chrono::steady_clock::now();
  bool killed = false;
  char buf[4096];
  for (;;) {
    DWORD avail = 0;
    while (PeekNamedPipe(errR, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
      DWORD n = 0;
      if (!ReadFile(errR, buf, (DWORD)std::min<size_t>(avail, sizeof buf), &n, nullptr) || n == 0) break;
      if (r.output.size() < 1000000) r.output.append(buf, n);
    }
    if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) {
      while (PeekNamedPipe(errR, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        DWORD n = 0;
        if (!ReadFile(errR, buf, (DWORD)std::min<size_t>(avail, sizeof buf), &n, nullptr) || n == 0) break;
        if (r.output.size() < 1000000) r.output.append(buf, n);
      }
      break;
    }
    if (!killed) {
      r.cancelled = stale();
      r.timedOut = std::chrono::steady_clock::now() - begin > std::chrono::seconds(PROC_TIMEOUT_SEC);
      if (r.cancelled || r.timedOut) { TerminateJobObject(job, 1); killed = true; }
    }
  }
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  r.exitCode = (int)code;
  CloseHandle(job); // kills leftover processes so the writer thread always exits
  writer.join();
  CloseHandle(errR);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return r;
}
#else
static ProcResult runProcess(const fs::path &exe, const std::vector<std::string> &args,
                             const std::string &input, const fs::path &cwd,
                             const std::function<bool()> &stale) {
  ProcResult r;
  int in[2], err[2];
  if (pipe(in) != 0) return r;
  if (pipe(err) != 0) { close(in[0]); close(in[1]); return r; }
  for (int fd : {in[0], in[1], err[0], err[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);

  // Only async-signal-safe calls are allowed after fork, so build argv/envp beforehand
  std::string exeS = exe.string(), dirS = cwd.string();
  std::vector<std::string> argStore{exeS};
  argStore.insert(argStore.end(), args.begin(), args.end());
  std::vector<char *> argv;
  for (auto &a : argStore) argv.push_back(&a[0]);
  argv.push_back(nullptr);
  std::vector<std::string> envStore;
  for (char **e = environ; *e; ++e) {
    std::string v = *e;
    if (v.rfind("LC_ALL=", 0) == 0 || v.rfind("LC_MESSAGES=", 0) == 0 || v.rfind("LANGUAGE=", 0) == 0) continue;
    envStore.push_back(v);
  }
  envStore.push_back("LC_MESSAGES=C"); // fixed message language for parsing
  std::vector<char *> envp;
  for (auto &a : envStore) envp.push_back(&a[0]);
  envp.push_back(nullptr);

  pid_t pid = fork();
  if (pid == 0) {
    setpgid(0, 0);
    dup2(in[0], 0);
    int nul = open("/dev/null", O_WRONLY);
    if (nul >= 0) dup2(nul, 1);
    dup2(err[1], 2);
    if (chdir(dirS.c_str()) != 0) _exit(126);
    execve(exeS.c_str(), argv.data(), envp.data());
    _exit(127);
  }
  close(in[0]);
  close(err[1]);
  if (pid < 0) { close(in[1]); close(err[0]); return r; }
  setpgid(pid, pid);
  r.started = true;
  fcntl(in[1], F_SETFL, O_NONBLOCK);

  int wfd = in[1];
  size_t off = 0;
  auto begin = std::chrono::steady_clock::now();
  bool killed = false;
  char buf[4096];
  for (;;) {
    if (wfd >= 0 && off >= input.size()) { close(wfd); wfd = -1; }
    pollfd p[2] = {{err[0], POLLIN, 0}, {wfd, POLLOUT, 0}};
    poll(p, 2, 20);
    if (wfd >= 0 && (p[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
      ssize_t n = write(wfd, input.data() + off, input.size() - off);
      if (n > 0) off += static_cast<size_t>(n);
      else if (n < 0 && errno != EAGAIN && errno != EINTR) off = input.size();
    }
    if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      ssize_t n = read(err[0], buf, sizeof buf);
      if (n > 0) {
        if (r.output.size() < 1000000) r.output.append(buf, static_cast<size_t>(n));
      } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
        break;
      }
    }
    if (!killed) {
      r.cancelled = stale();
      r.timedOut = std::chrono::steady_clock::now() - begin > std::chrono::seconds(PROC_TIMEOUT_SEC);
      if (r.cancelled || r.timedOut) { kill(-pid, SIGKILL); killed = true; break; }
    }
  }
  if (wfd >= 0) close(wfd);
  close(err[0]);
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return r;
}
#endif

// ============================================================ Syntax checking
enum class Level { Error, Warning, Note };

struct Diag {
  Level level = Level::Error;
  int line = 0, col = 0; // col is a 1-based byte column
  fs::path file;         // empty means the current file
  std::string message;
};

struct CheckJob {
  unsigned long gen = 0;
  int docId = 0;
  unsigned long rev = 0;
  fs::path compiler, dir;
  std::string source;
};

struct CheckResult {
  unsigned long gen = 0;
  int docId = 0;
  unsigned long rev = 0;
  std::vector<Diag> diags;
  std::string failure; // non-empty when the check itself failed
};

static std::vector<Diag> parseDiags(const std::string &out, const fs::path &dir) {
  static const struct { const char *tag; Level level; } tags[] = {
      {": fatal error: ", Level::Error}, {": error: ", Level::Error},
      {": warning: ", Level::Warning}, {": note: ", Level::Note}};
  std::vector<Diag> v;
  std::stringstream ss(out);
  std::string line;
  auto number = [](std::string &s, int &n) { // strip a trailing ":number"
    size_t c = s.rfind(':');
    if (c == std::string::npos || c + 1 >= s.size()) return false;
    for (size_t i = c + 1; i < s.size(); ++i)
      if (s[i] < '0' || s[i] > '9') return false;
    n = std::atoi(s.c_str() + c + 1);
    s.erase(c);
    return true;
  };
  while (std::getline(ss, line) && v.size() < 500) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
#ifdef _WIN32
    if (!validUtf8(line)) line = narrow(widen(line, CP_ACP));
#endif
    size_t best = std::string::npos;
    size_t tagLen = 0;
    Level level = Level::Error;
    for (const auto &t : tags) {
      size_t p = line.find(t.tag);
      if (p < best) { best = p; tagLen = std::strlen(t.tag); level = t.level; }
    }
    if (best == std::string::npos) continue;
    Diag d;
    d.level = level;
    d.message = line.substr(best + tagLen);
    std::string where = line.substr(0, best);
    int a = 0, b = 0;
    if (number(where, a)) {
      if (number(where, b)) { d.line = b; d.col = a; }
      else d.line = a;
    }
    if (where != "<stdin>" && d.line > 0) {
      fs::path p = fromU8(where);
      d.file = p.is_absolute() ? p : (dir / p).lexically_normal();
    }
    v.push_back(d);
  }
  return v;
}

class Checker {
public:
  std::atomic<unsigned long> latest{0};

  void start(Fl_Awake_Handler cb) {
    notify_ = cb;
    thread_ = std::thread([this] { loop(); });
  }
  void stop() {
    if (!thread_.joinable()) return;
    {
      std::lock_guard<std::mutex> lk(m_);
      quit_ = true;
      ++latest;
    }
    cv_.notify_one();
    thread_.join();
  }
  void cancel() { ++latest; }
  void submit(CheckJob job) {
    {
      std::lock_guard<std::mutex> lk(m_);
      job.gen = ++latest;
      job_ = std::move(job);
      pending_ = true;
    }
    cv_.notify_one();
  }
  std::vector<CheckResult> take() {
    std::lock_guard<std::mutex> lk(m_);
    std::vector<CheckResult> r;
    r.swap(done_);
    return r;
  }

private:
  void loop() {
    for (;;) {
      CheckJob job;
      {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait(lk, [this] { return quit_ || pending_; });
        if (quit_) return;
        job = std::move(job_);
        pending_ = false;
      }
      CheckResult res = run(job);
      if (job.gen != latest) continue; // drop stale results
      {
        std::lock_guard<std::mutex> lk(m_);
        done_.push_back(std::move(res));
      }
      Fl::awake(notify_, nullptr);
    }
  }
  CheckResult run(const CheckJob &job) {
    CheckResult res;
    res.gen = job.gen;
    res.docId = job.docId;
    res.rev = job.rev;
    auto stale = [this, &job] { return job.gen != latest.load(); };
    bool clang = lowerAscii(u8(job.compiler.stem())).find("clang") != std::string::npos;
    std::vector<std::string> base = {"-fsyntax-only", "-Wall", "-Wextra"};
    std::vector<std::string> extra = clang
        ? std::vector<std::string>{"-fno-caret-diagnostics", "-fno-color-diagnostics"}
        : std::vector<std::string>{"-fdiagnostics-column-unit=byte", "-fno-diagnostics-show-caret",
                                   "-fdiagnostics-color=never"};
    std::vector<std::string> tail = {"-iquote", ".", "-x", "c", "-"};
    std::vector<std::string> args = base;
    args.insert(args.end(), extra.begin(), extra.end());
    args.insert(args.end(), tail.begin(), tail.end());
    ProcResult p = runProcess(job.compiler, args, job.source, job.dir, stale);
    if (p.started && !p.cancelled && (p.output.find("unrecognized command") != std::string::npos ||
                                      p.output.find("unknown argument") != std::string::npos)) {
      args = base; // old compilers reject the extra format options
      args.insert(args.end(), tail.begin(), tail.end());
      p = runProcess(job.compiler, args, job.source, job.dir, stale);
    }
    if (!p.started) res.failure = "Cannot start compiler " + u8(job.compiler);
    else if (p.timedOut) res.failure = "Syntax check timed out and was stopped";
    else {
      res.diags = parseDiags(p.output, job.dir);
      if (p.exitCode != 0 && res.diags.empty() && !p.cancelled)
        res.failure = "Compiler failed: " + p.output.substr(0, p.output.find('\n'));
    }
    return res;
  }

  std::thread thread_;
  std::mutex m_;
  std::condition_variable cv_;
  CheckJob job_;
  bool pending_ = false, quit_ = false;
  std::vector<CheckResult> done_;
  Fl_Awake_Handler notify_ = nullptr;
};

// ============================================================ C syntax highlighting
// Style chars: A plain B keyword C type D string E char F number G preprocessor H comment
// Same char +8: error line background, +16: warning line background
static const int STYLE_BASE = 8, STYLE_COUNT = 24;

static void lexC(const std::string &s, std::string &st) {
  static const std::set<std::string> keywords = {
      "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
      "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static",
      "struct", "switch", "typedef", "union", "volatile", "while", "_Alignas", "_Alignof",
      "_Atomic", "_Generic", "_Noreturn", "_Static_assert", "_Thread_local", "alignas",
      "alignof", "static_assert", "thread_local", "true", "false", "nullptr", "typeof", "constexpr"};
  static const std::set<std::string> types = {
      "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "_Bool",
      "bool", "_Complex", "_Imaginary", "FILE", "size_t", "ssize_t", "ptrdiff_t", "wchar_t"};
  auto identStart = [](unsigned char c) { return c == '_' || c >= 0x80 || std::isalpha(c); };
  auto identChar = [&](unsigned char c) { return identStart(c) || std::isdigit(c); };

  const size_t n = s.size();
  st.assign(n, 'A');
  auto paint = [&](size_t a, size_t b, char c) { std::fill(st.begin() + a, st.begin() + b, c); };
  bool lineStart = true, inPP = false, include = false;
  size_t i = 0;
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '\n') {
      if (!(i > 0 && s[i - 1] == '\\')) inPP = include = false;
      lineStart = true;
      ++i;
      continue;
    }
    if (std::isspace(c)) { st[i] = inPP ? 'G' : 'A'; ++i; continue; }
    if (c == '/' && i + 1 < n && s[i + 1] == '/') {
      size_t e = i;
      while (e < n && !(s[e] == '\n' && s[e - 1] != '\\')) ++e;
      paint(i, e, 'H');
      i = e;
      continue;
    }
    if (c == '/' && i + 1 < n && s[i + 1] == '*') {
      size_t e = s.find("*/", i + 2);
      e = e == std::string::npos ? n : e + 2;
      paint(i, e, 'H');
      i = e;
      continue;
    }
    if (c == '#' && lineStart) {
      size_t e = i + 1;
      while (e < n && (s[e] == ' ' || s[e] == '\t')) ++e;
      size_t w = e;
      while (e < n && identChar(static_cast<unsigned char>(s[e]))) ++e;
      include = s.compare(w, e - w, "include") == 0;
      inPP = true;
      lineStart = false;
      paint(i, e, 'G');
      i = e;
      continue;
    }
    lineStart = false;
    if (include && c == '<') {
      size_t e = i + 1;
      while (e < n && s[e] != '>' && s[e] != '\n') ++e;
      if (e < n && s[e] == '>') ++e;
      paint(i, e, 'D');
      i = e;
      continue;
    }
    size_t q = i; // position of the quote (L u U u8 prefixes allowed)
    if (c == 'L' || c == 'U' || c == 'u') {
      q = i + 1;
      if (c == 'u' && q < n && s[q] == '8') ++q;
      if (!(q < n && (s[q] == '"' || s[q] == '\''))) q = i;
    }
    if (s[q] == '"' || s[q] == '\'') {
      char quote = s[q];
      size_t e = q + 1;
      while (e < n && s[e] != quote && s[e] != '\n') {
        if (s[e] == '\\' && e + 1 < n) ++e;
        ++e;
      }
      if (e < n && s[e] == quote) ++e;
      paint(i, e, quote == '"' ? 'D' : 'E');
      i = e;
      continue;
    }
    if (std::isdigit(c) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
      bool hex = c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X');
      size_t e = i + 1;
      while (e < n) {
        unsigned char d = static_cast<unsigned char>(s[e]);
        char prev = s[e - 1];
        bool sign = (d == '+' || d == '-') &&
                    (hex ? (prev == 'p' || prev == 'P') : (prev == 'e' || prev == 'E'));
        if (!(std::isalnum(d) || d == '.' || d == '_' || d == '\'' || sign)) break;
        ++e;
      }
      paint(i, e, 'F');
      i = e;
      continue;
    }
    if (identStart(c)) {
      size_t e = i + 1;
      while (e < n && identChar(static_cast<unsigned char>(s[e]))) ++e;
      std::string w = s.substr(i, e - i);
      char style = inPP ? 'G' : 'A';
      if (keywords.count(w)) style = 'B';
      else if (types.count(w) || (w.size() > 2 && w.compare(w.size() - 2, 2, "_t") == 0)) style = 'C';
      paint(i, e, style);
      i = e;
      continue;
    }
    st[i] = inPP ? 'G' : 'A';
    ++i;
  }
}

// ============================================================ Documents and widgets
class Editor;

struct Doc {
  int id = 0;
  fs::path path;      // empty until first saved
  std::string untitled;
  Fl_Text_Buffer *text = nullptr, *style = nullptr;
  Fl_Group *page = nullptr;
  Editor *editor = nullptr;
  std::string saved;  // content on disk, used to detect modification
  bool bom = false, crlf = false, mixed = false, modified = false;
  unsigned long rev = 1, checkedRev = 0;
  std::vector<Diag> diags;
  std::string checkNote;
  fs::file_time_type mtime{};

  std::string name() const { return path.empty() ? untitled : u8(path.filename()); }
};

// Ctrl/Alt/function keys go to the application first so the editor does not swallow them
static bool appKey();
static void statusChanged();
static bool currentDocDiags(const Editor *ed, const std::vector<Diag> *&out);

class Editor : public Fl_Text_Editor {
public:
  Editor(int X, int Y, int W, int H) : Fl_Text_Editor(X, Y, W, H) {
    add_key_binding(FL_Enter, FL_TEXT_EDITOR_ANY_STATE, newline);
    add_key_binding(FL_KP_Enter, FL_TEXT_EDITOR_ANY_STATE, newline);
  }
  int handle(int e) override {
    if (e == FL_KEYBOARD && appKey()) return 1;
    int r = Fl_Text_Editor::handle(e);
    if (e == FL_KEYBOARD || e == FL_PUSH || e == FL_DRAG || e == FL_RELEASE || e == FL_PASTE)
      statusChanged();
    return r;
  }
  void draw() override {
    Fl_Text_Editor::draw();
    const std::vector<Diag> *diags = nullptr;
    if (!buffer() || !currentDocDiags(this, diags)) return;
    fl_push_clip(x(), y(), w(), h());
    for (Level pass : {Level::Warning, Level::Error}) // errors are drawn last so they win
    for (const Diag &d : *diags) {
      if (!d.file.empty() || d.line < 1 || d.level != pass) continue;
      int pos = buffer()->skip_lines(0, d.line - 1), X = 0, Y = 0;
      if (position_to_xy(pos, &X, &Y))
        fl_rectf(x() + 2, Y, 4, mMaxsize > 0 ? mMaxsize : textsize(),
                 d.level == Level::Error ? fl_rgb_color(200, 0, 0) : fl_rgb_color(190, 120, 0));
    }
    fl_pop_clip();
  }
  void recalc() {
    display_needs_recalc();
    redraw();
  }
  // Enter: keep the current indentation, indent one more level after '{'
  static int newline(int, Fl_Text_Editor *ed) {
    Fl_Text_Buffer *b = ed->buffer();
    int a = 0, z = 0;
    if (b->selection_position(&a, &z)) {
      b->remove_selection();
      ed->insert_position(a);
    }
    int pos = ed->insert_position();
    int start = b->line_start(pos);
    char *before = b->text_range(start, pos);
    std::string line = before;
    free(before);
    size_t n = 0;
    while (n < line.size() && (line[n] == ' ' || line[n] == '\t')) ++n;
    std::string indent = line.substr(0, n);
    size_t last = line.find_last_not_of(" \t");
    if (last != std::string::npos && line[last] == '{')
      indent += (!indent.empty() && indent[0] == ' ') ? "    " : "\t";
    ed->insert(("\n" + indent).c_str());
    ed->show_insert_position();
    ed->set_changed();
    return 1;
  }
};

// Draggable splitter
class Splitter : public Fl_Box {
public:
  bool vertical; // true: vertical bar, dragged left/right
  std::function<void(int)> onDrag;
  Splitter(bool v) : Fl_Box(0, 0, 1, 1), vertical(v) { box(FL_FLAT_BOX); }
  int handle(int e) override {
    switch (e) {
      case FL_ENTER:
        if (active()) window()->cursor(vertical ? FL_CURSOR_WE : FL_CURSOR_NS);
        return 1;
      case FL_LEAVE: window()->cursor(FL_CURSOR_DEFAULT); return 1;
      case FL_PUSH: return 1;
      case FL_DRAG:
        if (onDrag) onDrag(vertical ? Fl::event_x() : Fl::event_y());
        return 1;
      case FL_RELEASE: return 1;
    }
    return Fl_Box::handle(e);
  }
};

static const int PAD = 6, MENU_H = 28, STATUS_H = 26, TAB_H = 28, HEADER_H = 26;

// Middle area: tree | tabbed editors / problem panel; only the editors stretch on resize
class Body : public Fl_Group {
public:
  Fl_Tree *tree = nullptr;
  Splitter *vsplit = nullptr, *hsplit = nullptr;
  Fl_Tabs *tabs = nullptr;
  Fl_Box *welcome = nullptr;
  Fl_Button *header = nullptr;
  Fl_Hold_Browser *problems = nullptr;
  int treeW = 240, panelH = 160;
  bool collapsed = false;

  Body(int X, int Y, int W, int H) : Fl_Group(X, Y, W, H) {}
  void resize(int X, int Y, int W, int H) override {
    Fl_Widget::resize(X, Y, W, H);
    layout();
  }
  void layout() {
    int inner = w() - 2 * PAD;
    int tw = std::max(120, std::min(treeW, inner - 320));
    int ph = collapsed ? HEADER_H : std::max(90, std::min(panelH, h() - 180));
    int top = h() - ph - PAD;
    int X = x() + PAD, ex = X + tw + PAD, ew = inner - tw - PAD;
    tree->resize(X, y(), tw, top);
    vsplit->resize(X + tw, y(), PAD, top);
    tabs->resize(ex, y(), ew, top);
    welcome->resize(ex, y(), ew, top);
    for (int i = 0; i < tabs->children(); ++i) tabs->child(i)->resize(ex, y() + TAB_H, ew, top - TAB_H);
    hsplit->resize(X, y() + top, inner, PAD);
    header->resize(X, y() + top + PAD, inner, HEADER_H);
    problems->resize(X, y() + top + PAD + HEADER_H, inner, std::max(1, ph - HEADER_H));
    if (collapsed) { problems->hide(); hsplit->deactivate(); }
    else { problems->show(); hsplit->activate(); }
    redraw();
  }
};

// Directory tree that opens files with Enter
class Tree : public Fl_Tree {
public:
  std::function<void(Fl_Tree_Item *)> onEnter;
  using Fl_Tree::Fl_Tree;
  int handle(int e) override {
    if (e == FL_KEYBOARD && (Fl::event_key() == FL_Enter || Fl::event_key() == FL_KP_Enter)) {
      if (Fl_Tree_Item *it = get_item_focus()) {
        if (onEnter) onEnter(it);
        return 1;
      }
    }
    return Fl_Tree::handle(e);
  }
};

class MainWindow : public Fl_Double_Window {
public:
  using Fl_Double_Window::Fl_Double_Window;
  int handle(int e) override {
    if (e == FL_SHORTCUT) {
      if (appKey()) return 1;
      if (Fl::event_key() == FL_Escape) return 1; // Esc must not close the main window
    }
    return Fl_Double_Window::handle(e);
  }
};

// ============================================================ Font dialog
class Preview : public Fl_Widget {
public:
  Fl_Font font = FL_COURIER;
  int size = 14;
  Preview(int X, int Y, int W, int H) : Fl_Widget(X, Y, W, H) {}
  void draw() override {
    fl_draw_box(FL_DOWN_BOX, x(), y(), w(), h(), FL_WHITE);
    fl_push_clip(x() + 3, y() + 3, w() - 6, h() - 6);
    fl_font(font, size);
    fl_color(FL_BLACK);
    static const char *lines[] = {"#include <stdio.h>", "int main(void) {",
                                  "    printf(\"Hello, world %d\\n\", 0x1F);",
                                  "    return 0; // 0O 1lI {}[]", "}"};
    int Y = y() + 6 + size;
    for (const char *l : lines) {
      fl_draw(l, x() + 8, Y);
      Y += fl_height() + 2;
    }
    fl_pop_clip();
  }
};

struct FontDialog {
  struct Entry { Fl_Font id; std::string name; int mono; }; // mono: -1 not tested yet
  static std::vector<Entry> &fonts() {
    static std::vector<Entry> list;
    if (list.empty()) {
      Fl_Font count = Fl::set_fonts("*");
      std::set<std::string> seen;
      for (Fl_Font i = 0; i < count; ++i) {
        int attr = 0;
        const char *name = Fl::get_font_name(i, &attr);
        if (name && *name && attr == 0 && seen.insert(name).second) list.push_back({i, name, -1});
      }
      std::sort(list.begin(), list.end(), [](const Entry &a, const Entry &b) {
        return lowerAscii(a.name) < lowerAscii(b.name);
      });
    }
    return list;
  }
  static bool isMono(Entry &e) {
    if (e.mono < 0) {
      fl_font(e.id, 16);
      double a = fl_width("i"), b = fl_width("W"), c = fl_width("m"), d = fl_width(" ");
      e.mono = (a > 0 && a == b && b == c && c == d) ? 1 : 0;
    }
    return e.mono == 1;
  }

  Fl_Double_Window win{560, 460, "Select Code Font"};
  Fl_Input search{70, 10, 310, 28, "Search:"};
  Fl_Check_Button mono{392, 10, 158, 28, "Monospace only"};
  Fl_Hold_Browser list{10, 46, 540, 220};
  Fl_Spinner size{60, 274, 80, 28, "Size:"};
  Preview preview{10, 310, 540, 104};
  Fl_Return_Button ok{360, 424, 90, 28, "OK"};
  Fl_Button cancel{460, 424, 90, 28, "Cancel"};
  Fl_Font chosen;
  bool accepted = false;

  FontDialog(Fl_Font current, int currentSize) : chosen(current) {
    win.end();
    size.range(8, 48);
    size.step(1);
    size.value(currentSize);
    list.format_char(0);
    preview.font = current;
    preview.size = currentSize;
    search.when(FL_WHEN_CHANGED);
    search.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->fill(); }, this);
    mono.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->fill(); }, this);
    list.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->update(); }, this);
    size.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->update(); }, this);
    ok.callback([](Fl_Widget *, void *p) {
      auto *d = static_cast<FontDialog *>(p);
      d->update();
      d->accepted = true;
      d->win.hide();
    }, this);
    cancel.callback([](Fl_Widget *, void *p) { static_cast<FontDialog *>(p)->win.hide(); }, this);
    fill();
  }
  void fill() {
    list.clear();
    std::string key = lowerAscii(search.value());
    for (Entry &e : fonts()) {
      if (!key.empty() && lowerAscii(e.name).find(key) == std::string::npos) continue;
      if (mono.value() && !isMono(e)) continue;
      list.add(e.name.c_str(), reinterpret_cast<void *>(static_cast<intptr_t>(e.id)));
      if (e.id == chosen) {
        list.value(list.size());
        list.middleline(list.size());
      }
    }
    list.redraw();
  }
  void update() {
    if (list.value() > 0)
      chosen = static_cast<Fl_Font>(reinterpret_cast<intptr_t>(list.data(list.value())));
    preview.font = chosen;
    preview.size = static_cast<int>(size.value());
    preview.redraw();
  }
  bool run() {
    win.set_modal();
    win.show();
    while (win.shown()) Fl::wait();
    return accepted;
  }
};

// ============================================================ Application
enum Cmd {
  CMD_WORKSPACE, CMD_REFRESH, CMD_NEW, CMD_OPEN, CMD_SAVE, CMD_SAVE_AS, CMD_SAVE_ALL, CMD_CLOSE,
  CMD_QUIT, CMD_UNDO, CMD_REDO, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_SELECT_ALL, CMD_FIND,
  CMD_REPLACE, CMD_GOTO, CMD_WRAP, CMD_PANEL, CMD_NEXT_TAB, CMD_PREV_TAB, CMD_ZOOM_IN,
  CMD_ZOOM_OUT, CMD_ZOOM_RESET, CMD_CHECK, CMD_FONT, CMD_KEYS, CMD_ABOUT
};

static const int DEFAULT_FONT_SIZE = 14;

class App {
public:
  MainWindow *win = nullptr;
  Fl_Menu_Bar *menu = nullptr;
  Body *body = nullptr;
  Fl_Box *stPos = nullptr, *stEnc = nullptr, *stMod = nullptr, *stCheck = nullptr;
  Fl_Group *status = nullptr;

  fs::path workspace;
  std::vector<std::unique_ptr<Doc>> docs;
  int nextId = 1, untitledNo = 1;
  Fl_Font font = FL_COURIER;
  int fontSize = DEFAULT_FONT_SIZE;
  bool wrap = true;
  Fl_Text_Display::Style_Table_Entry styles[STYLE_COUNT];
  Checker checker;

  struct Node { fs::path path; bool dir; bool loaded; };
  std::map<const Fl_Tree_Item *, Node> nodes;
  std::vector<Diag> shown; // entries matching the rows of the problem panel

  Fl_Double_Window *findWin = nullptr;
  Fl_Input *findIn = nullptr, *replIn = nullptr;
  Fl_Check_Button *findCase = nullptr;
  Fl_Button *replOne = nullptr, *replAll = nullptr;
  Fl_Box *findMsg = nullptr;

  // ---------------------------------------------------------- User interface
  void build() {
    win = new MainWindow(1200, 800, "C Editor");
    menu = new Fl_Menu_Bar(0, 0, 1200, MENU_H);
    buildMenu();

    body = new Body(0, MENU_H + PAD, 1200, 800 - MENU_H - STATUS_H - PAD);
    body->tree = new Tree(0, 0, 10, 10);
    body->vsplit = new Splitter(true);
    body->tabs = new Fl_Tabs(0, 0, 100, 100);
    body->tabs->end();
    body->welcome = new Fl_Box(FL_DOWN_BOX, 0, 0, 10, 10,
                               "Click a file in the tree to open it,\nor press Ctrl+N (new) / Ctrl+O (open)");
    body->hsplit = new Splitter(false);
    body->header = new Fl_Button(0, 0, 10, 10);
    body->problems = new Fl_Hold_Browser(0, 0, 10, 10);
    body->end();

    status = new Fl_Group(0, 800 - STATUS_H, 1200, STATUS_H);
    stPos = statusBox(PAD, 150);
    stEnc = statusBox(PAD + 150, 150);
    stMod = statusBox(PAD + 300, 90);
    stCheck = statusBox(PAD + 390, 1200 - 2 * PAD - 390);
    status->resizable(stCheck);
    status->end();
    win->end();
    win->resizable(body);
    win->size_range(720, 460);
    win->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->quit(); }, this);

    Tree *tree = static_cast<Tree *>(body->tree);
    tree->selectmode(FL_TREE_SELECT_SINGLE);
    tree->item_reselect_mode(FL_TREE_SELECTABLE_ALWAYS);
    tree->sortorder(FL_TREE_SORT_NONE);
    tree->box(FL_DOWN_BOX);
    tree->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->treeEvent(); }, this);
    tree->onEnter = [this](Fl_Tree_Item *it) { activate(it, true); };

    body->tabs->handle_overflow(Fl_Tabs::OVERFLOW_PULLDOWN);
    body->tabs->selection_color(FL_WHITE);
    body->tabs->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->tabChanged(); }, this);
    body->welcome->labelcolor(fl_rgb_color(70, 70, 70));

    body->vsplit->onDrag = [this](int ex) {
      body->treeW = std::max(120, std::min(ex - body->x() - PAD, body->w() - 320 - 2 * PAD));
      body->layout();
    };
    body->hsplit->onDrag = [this](int ey) {
      body->panelH = std::max(90, std::min(body->y() + body->h() - ey, body->h() - 180));
      body->layout();
    };
    body->header->box(FL_THIN_UP_BOX);
    body->header->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    body->header->clear_visible_focus();
    body->header->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->togglePanel(); }, this);

    static int columns[] = {76, 60, 50, 0};
    body->problems->column_widths(columns);
    body->problems->column_char('\t');
    body->problems->when(FL_WHEN_RELEASE_ALWAYS);
    body->problems->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->problemClicked(); }, this);

    buildStyles();
    buildFindDialog();
    body->layout();
    refreshAll();
  }

  Fl_Box *statusBox(int X, int W) {
    Fl_Box *b = new Fl_Box(FL_THIN_DOWN_BOX, X, 800 - STATUS_H, W, STATUS_H - 2, "");
    b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    b->labelsize(13);
    return b;
  }

  void buildMenu() {
    auto add = [this](const char *path, int key, Cmd c, int flags = 0) {
      menu->add(path, key, menuCb, reinterpret_cast<void *>(static_cast<intptr_t>(c)), flags);
    };
    add("&File/Open &Workspace...", FL_CTRL + FL_SHIFT + 'o', CMD_WORKSPACE);
    add("&File/&Refresh Tree", FL_F + 5, CMD_REFRESH, FL_MENU_DIVIDER);
    add("&File/&New", FL_CTRL + 'n', CMD_NEW);
    add("&File/&Open...", FL_CTRL + 'o', CMD_OPEN, FL_MENU_DIVIDER);
    add("&File/&Save", FL_CTRL + 's', CMD_SAVE);
    add("&File/Save &As...", FL_CTRL + FL_SHIFT + 's', CMD_SAVE_AS);
    add("&File/Save A&ll", FL_CTRL + FL_ALT + 's', CMD_SAVE_ALL, FL_MENU_DIVIDER);
    add("&File/&Close Tab", FL_CTRL + 'w', CMD_CLOSE);
    add("&File/E&xit", FL_CTRL + 'q', CMD_QUIT);
    add("&Edit/&Undo", FL_CTRL + 'z', CMD_UNDO);
    add("&Edit/&Redo", FL_CTRL + 'y', CMD_REDO, FL_MENU_DIVIDER);
    add("&Edit/Cu&t", FL_CTRL + 'x', CMD_CUT);
    add("&Edit/&Copy", FL_CTRL + 'c', CMD_COPY);
    add("&Edit/&Paste", FL_CTRL + 'v', CMD_PASTE);
    add("&Edit/Select &All", FL_CTRL + 'a', CMD_SELECT_ALL, FL_MENU_DIVIDER);
    add("&Edit/&Find...", FL_CTRL + 'f', CMD_FIND);
    add("&Edit/&Replace...", FL_CTRL + 'h', CMD_REPLACE);
    add("&Edit/&Go to Line...", FL_CTRL + 'g', CMD_GOTO);
    add("&View/&Word Wrap", 0, CMD_WRAP, FL_MENU_TOGGLE | FL_MENU_VALUE);
    add("&View/&Problems Panel", FL_CTRL + 'j', CMD_PANEL, FL_MENU_TOGGLE | FL_MENU_VALUE | FL_MENU_DIVIDER);
    add("&View/&Next Tab", FL_CTRL + FL_Tab, CMD_NEXT_TAB);
    add("&View/Previous Ta&b", FL_CTRL + FL_SHIFT + FL_Tab, CMD_PREV_TAB, FL_MENU_DIVIDER);
    add("&View/Zoom &In", FL_CTRL + '+', CMD_ZOOM_IN);
    add("&View/Zoom &Out", FL_CTRL + '-', CMD_ZOOM_OUT);
    add("&View/Reset &Zoom", FL_CTRL + '0', CMD_ZOOM_RESET);
    add("&Tools/&Check Syntax", FL_F + 7, CMD_CHECK);
    add("&Tools/Select &Font...", FL_CTRL + FL_SHIFT + 'f', CMD_FONT);
    add("&Help/&Keyboard Shortcuts", FL_F + 1, CMD_KEYS);
    add("&Help/&About", 0, CMD_ABOUT);
  }

  static void menuCb(Fl_Widget *, void *data);

  void setToggle(Cmd c, bool on) {
    for (int i = 0; i < menu->size(); ++i) {
      Fl_Menu_Item *m = const_cast<Fl_Menu_Item *>(menu->menu() + i);
      if (m->label() && m->callback_ == menuCb &&
          reinterpret_cast<intptr_t>(m->user_data()) == c) {
        if (on) m->set();
        else m->clear();
      }
    }
  }

  void command(Cmd c) {
    Doc *d = current();
    switch (c) {
      case CMD_WORKSPACE: chooseWorkspace(); break;
      case CMD_REFRESH: refreshTree(); break;
      case CMD_NEW: newDoc(); break;
      case CMD_OPEN: chooseOpen(); break;
      case CMD_SAVE: if (d) save(*d); break;
      case CMD_SAVE_AS: if (d) saveAs(*d); break;
      case CMD_SAVE_ALL: saveAll(); break;
      case CMD_CLOSE: if (d) closeDoc(d->id); break;
      case CMD_QUIT: quit(); break;
      case CMD_UNDO: if (d) Fl_Text_Editor::kf_undo(0, d->editor); break;
      case CMD_REDO: if (d) Fl_Text_Editor::kf_redo(0, d->editor); break;
      case CMD_CUT: if (d) Fl_Text_Editor::kf_cut(0, d->editor); break;
      case CMD_COPY: if (d) Fl_Text_Editor::kf_copy(0, d->editor); break;
      case CMD_PASTE: if (d) Fl_Text_Editor::kf_paste(0, d->editor); break;
      case CMD_SELECT_ALL: if (d) Fl_Text_Editor::kf_select_all(0, d->editor); break;
      case CMD_FIND: showFind(false); break;
      case CMD_REPLACE: showFind(true); break;
      case CMD_GOTO: gotoLine(); break;
      case CMD_WRAP:
        wrap = !wrap;
        setToggle(CMD_WRAP, wrap);
        for (auto &doc : docs) applyView(*doc);
        break;
      case CMD_PANEL: togglePanel(); break;
      case CMD_NEXT_TAB: cycleTab(1); break;
      case CMD_PREV_TAB: cycleTab(-1); break;
      case CMD_ZOOM_IN: setFont(font, fontSize + 1); break;
      case CMD_ZOOM_OUT: setFont(font, fontSize - 1); break;
      case CMD_ZOOM_RESET: setFont(font, DEFAULT_FONT_SIZE); break;
      case CMD_CHECK:
        if (body->collapsed) togglePanel();
        runCheck();
        break;
      case CMD_FONT: chooseFont(); break;
      case CMD_KEYS:
        fl_message_title("Keyboard Shortcuts");
        fl_message("%s",
                   "Ctrl+N New    Ctrl+O Open    Ctrl+Shift+O Open workspace\n"
                   "Ctrl+S Save    Ctrl+Shift+S Save as    Ctrl+Alt+S Save all\n"
                   "Ctrl+W Close tab    Ctrl+Tab / Ctrl+Shift+Tab Switch tabs\n"
                   "Ctrl+Z Undo    Ctrl+Y Redo    Ctrl+X/C/V/A Cut/Copy/Paste/All\n"
                   "Ctrl+F Find    Ctrl+H Replace    Ctrl+G Go to line\n"
                   "Ctrl+Plus/Minus/0 Font size    Ctrl+J Problems panel\n"
                   "F5 Refresh tree    F7 Check syntax    Ctrl+Q Exit");
        break;
      case CMD_ABOUT:
        fl_message_title("About");
        fl_message("%s", "cedit: a lightweight C editor\nC++17 + FLTK 1.4\nSettings last only for this session.");
        break;
    }
    updateStatus();
  }

  // ---------------------------------------------------------- Documents
  Doc *current() {
    Fl_Widget *v = body->tabs->children() ? body->tabs->value() : nullptr;
    for (auto &d : docs)
      if (d->page == v) return d.get();
    return nullptr;
  }
  Doc *byId(int id) {
    for (auto &d : docs)
      if (d->id == id) return d.get();
    return nullptr;
  }

  Doc &addDoc(const fs::path &path, const FileData &data) {
    auto owned = std::make_unique<Doc>();
    Doc &d = *owned;
    d.id = nextId++;
    d.path = path;
    if (path.empty()) d.untitled = "untitled-" + std::to_string(untitledNo++);
    d.bom = data.bom;
    d.crlf = data.crlf;
    d.mixed = data.mixed;
    d.saved = data.text;
    d.text = new Fl_Text_Buffer;
    d.style = new Fl_Text_Buffer;
    d.style->canUndo(0);
    d.text->canUndo(0); // loading must not enter the undo history
    d.text->text(data.text.c_str());
    d.text->canUndo(1);
    d.text->tab_distance(4);

    Fl_Group *tabs = body->tabs;
    int X = tabs->x(), Y = tabs->y() + TAB_H, W = tabs->w(), H = tabs->h() - TAB_H;
    Fl_Group::current(nullptr);
    d.page = new Fl_Group(X, Y, W, H);
    d.editor = new Editor(X, Y, W, H);
    d.page->end();
    d.page->resizable(d.editor);
    d.page->when(FL_WHEN_CLOSED);
    d.page->user_data(reinterpret_cast<void *>(static_cast<intptr_t>(d.id)));
    d.page->callback([](Fl_Widget *, void *p) {
      if (Fl::callback_reason() != FL_REASON_CLOSED) return;
      // deferred: we are still inside the tab widget event handler
      Fl::add_timeout(0.0, [](void *q) { instance->closeDoc(static_cast<int>(reinterpret_cast<intptr_t>(q))); }, p);
    });
    d.editor->buffer(d.text);
    d.editor->cursor_style(Fl_Text_Display::SIMPLE_CURSOR);
    d.editor->linenumber_align(FL_ALIGN_RIGHT);
    d.editor->linenumber_format("%d");
    d.editor->linenumber_fgcolor(fl_rgb_color(90, 90, 90));
    d.editor->linenumber_bgcolor(fl_rgb_color(238, 238, 238));
    // register after editor->buffer() so the style buffer updates before the display does
    d.text->add_modify_callback(modifiedCb, &d);
    tabs->add(d.page);
    docs.push_back(std::move(owned));
    highlight(d, false);
    applyView(d);
    refreshAll();
    selectDoc(d);
    return d;
  }

  void selectDoc(Doc &d) {
    body->tabs->value(d.page);
    tabChanged();
  }

  void tabChanged() {
    Doc *d = current();
    if (d) {
      d->editor->take_focus();
      if (d->checkedRev != d->rev) scheduleCheck();
    }
    refreshAll();
  }

  void cycleTab(int dir) {
    int n = static_cast<int>(docs.size());
    Doc *d = current();
    if (!d || n < 2) return;
    for (int i = 0; i < n; ++i)
      if (docs[i].get() == d) {
        selectDoc(*docs[(i + dir + n) % n]);
        return;
      }
  }

  void newDoc() { addDoc(fs::path(), FileData()); }

  bool openFile(const fs::path &p) {
    std::error_code ec;
    fs::path abs = fs::absolute(p, ec).lexically_normal();
    for (auto &d : docs)
      if (!d->path.empty() && samePath(d->path, abs)) {
        selectDoc(*d);
        return true;
      }
    FileData data;
    std::string err;
    if (!readFile(abs, data, err)) {
      error("Cannot open file", u8(abs) + "\n" + err);
      return false;
    }
    Doc &d = addDoc(abs, data);
    d.mtime = fs::last_write_time(abs, ec);
    return true;
  }

  void chooseOpen() {
    Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
    fc.title("Open File");
    fc.filter("C sources\t*.{c,h}\nAll files\t*");
    std::string dir = u8(workspace);
    fc.directory(dir.c_str());
    int r = fc.show();
    if (r == 0) openFile(fromU8(fc.filename()));
    else if (r < 0) error("Open failed", fc.errmsg());
  }

  bool writeDoc(Doc &d, const fs::path &path) {
    char *t = d.text->text();
    std::string text = t;
    free(t);
    std::string out = d.bom ? "\xEF\xBB\xBF" : "";
    if (d.crlf) {
      for (char c : text) {
        if (c == '\n') out += '\r';
        out += c;
      }
    } else {
      out += text;
    }
    std::string err;
    if (!writeFile(path, out, err)) {
      error("Save failed", u8(path) + "\n" + err + "\n\nYour changes are still in the editor.");
      return false;
    }
    std::error_code ec;
    d.path = path;
    d.saved = text;
    d.modified = false;
    d.mtime = fs::last_write_time(path, ec);
    for (auto &other : docs) other->checkedRev = 0; // headers may have changed
    highlight(d, true);
    scheduleCheck();
    refreshAll();
    return true;
  }

  bool save(Doc &d) {
    if (d.path.empty()) return saveAs(d);
    std::error_code ec;
    auto now = fs::last_write_time(d.path, ec);
    if (!ec && now != d.mtime) {
      fl_message_title("File changed on disk");
      if (fl_choice("'%s' was modified by another program. Overwrite it?", "Cancel", "Overwrite", nullptr,
                    escLabel(d.name()).c_str()) != 1)
        return false;
    }
    return writeDoc(d, d.path);
  }

  bool saveAs(Doc &d) {
    Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
    fc.title("Save As");
    fc.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM | Fl_Native_File_Chooser::NEW_FOLDER);
    fc.filter("C sources\t*.{c,h}\nAll files\t*");
    std::string dir = u8(d.path.empty() ? workspace : d.path.parent_path());
    std::string name = d.path.empty() ? d.untitled + ".c" : d.name();
    fc.directory(dir.c_str());
    fc.preset_file(name.c_str());
    int r = fc.show();
    if (r != 0) {
      if (r < 0) error("Save As failed", fc.errmsg());
      return false;
    }
    std::error_code ec;
    fs::path p = fs::absolute(fromU8(fc.filename()), ec).lexically_normal();
    for (auto &other : docs)
      if (other.get() != &d && !other->path.empty() && samePath(other->path, p)) {
        error("Save As failed", "That file is open in another tab. Close that tab first.");
        return false;
      }
    if (!writeDoc(d, p)) return false;
    refreshTree();
    return true;
  }

  void saveAll() {
    Doc *before = current();
    for (auto &d : docs) {
      if (!d->modified) continue;
      if (d->path.empty()) selectDoc(*d);
      if (!save(*d)) break;
    }
    if (before) selectDoc(*before);
  }

  // returns true if the document may be discarded
  bool confirmDiscard(Doc &d) {
    if (!d.modified) return true;
    selectDoc(d);
    fl_message_title("Unsaved changes");
    int c = fl_choice("'%s' has unsaved changes.", "Cancel", "Save", "Discard", escLabel(d.name()).c_str());
    if (c == 1) return save(d);
    return c == 2;
  }

  void removeDoc(Doc &d) {
    size_t i = 0;
    while (i < docs.size() && docs[i].get() != &d) ++i;
    checker.cancel();
    d.text->remove_modify_callback(modifiedCb, &d);
    Fl::focus(nullptr);
    body->tabs->remove(d.page);
    delete d.page; // destroy the editor before its buffers
    delete d.text;
    delete d.style;
    docs.erase(docs.begin() + static_cast<std::ptrdiff_t>(i));
    if (!docs.empty()) selectDoc(*docs[std::min(i, docs.size() - 1)]);
    refreshAll();
  }

  void closeDoc(int id) {
    Doc *d = byId(id);
    if (d && confirmDiscard(*d)) {
      Doc *again = byId(id);
      if (again) removeDoc(*again);
    }
  }

  // Close only after every prompt succeeds; cancelling any one changes nothing
  bool closeAll() {
    for (auto &d : docs)
      if (!confirmDiscard(*d)) return false;
    while (!docs.empty()) removeDoc(*docs.back());
    return true;
  }

  void quit() {
    if (Fl::modal() && Fl::modal() != win) return;
    if (!closeAll()) return;
    Fl::remove_timeout(checkTimer, this);
    checker.stop();
    findWin->hide();
    win->hide();
  }

  // ---------------------------------------------------------- Editor appearance
  void buildStyles() {
    const Fl_Color colors[STYLE_BASE] = {
        FL_BLACK,                  fl_rgb_color(0, 40, 160),  fl_rgb_color(0, 100, 110),
        fl_rgb_color(160, 20, 20), fl_rgb_color(150, 70, 0),  fl_rgb_color(110, 30, 150),
        fl_rgb_color(120, 80, 0),  fl_rgb_color(50, 110, 50)};
    for (int i = 0; i < STYLE_COUNT; ++i) {
      int bank = i / STYLE_BASE;
      Fl_Color bg = bank == 2 ? fl_rgb_color(255, 242, 190) : fl_rgb_color(255, 218, 218);
      styles[i] = {colors[i % STYLE_BASE], font, fontSize,
                   bank ? static_cast<unsigned>(Fl_Text_Display::ATTR_BGCOLOR_EXT) : 0u, bg};
    }
  }

  void applyView(Doc &d) {
    d.editor->textfont(font);
    d.editor->textsize(fontSize);
    d.editor->linenumber_font(font);
    d.editor->linenumber_size(fontSize);
    d.editor->highlight_data(d.style, styles, STYLE_COUNT, 0, nullptr, nullptr);
    updateLineNumberWidth(d);
    d.editor->wrap_mode(wrap ? Fl_Text_Display::WRAP_AT_BOUNDS : Fl_Text_Display::WRAP_NONE, 0);
    d.editor->recalc();
  }

  void updateLineNumberWidth(Doc &d) {
    int lines = d.text->count_lines(0, d.text->length()) + 1;
    int digits = std::max(3, static_cast<int>(std::to_string(lines).size()));
    fl_font(font, fontSize);
    int width = static_cast<int>(fl_width("9") * digits) + 18;
    if (d.editor->linenumber_width() != width) d.editor->linenumber_width(width);
  }

  void setFont(Fl_Font f, int size) {
    font = f;
    fontSize = std::max(8, std::min(48, size));
    buildStyles();
    for (auto &d : docs) {
      applyView(*d);
      d->editor->show_insert_position();
    }
  }

  void chooseFont() {
    FontDialog dlg(font, fontSize);
    if (dlg.run()) setFont(dlg.chosen, static_cast<int>(dlg.size.value()));
  }

  // Restyle; without redisplay, the style buffer selection tells the display what to redraw
  void highlight(Doc &d, bool redisplay) {
    char *t = d.text->text();
    std::string text = t;
    free(t);
    std::string st;
    if (isCFile(d.path) && text.size() < 4u * 1024 * 1024) lexC(text, st);
    else st.assign(text.size(), 'A');

    for (const Diag &g : d.diags) {
      if (!g.file.empty() || g.line < 1 || g.level == Level::Note) continue;
      int a = d.text->skip_lines(0, g.line - 1);
      int b = std::min(d.text->line_end(a) + 1, static_cast<int>(st.size()));
      int bank = g.level == Level::Error ? 1 : 2;
      for (int i = a; i < b; ++i) {
        int base = (st[i] - 'A') % STYLE_BASE;
        int old = (st[i] - 'A') / STYLE_BASE;
        if (old != 1) st[i] = static_cast<char>('A' + base + STYLE_BASE * bank);
      }
    }

    char *o = d.style->text();
    std::string old = o;
    free(o);
    if (old == st) return;
    size_t lo = 0, n = std::min(old.size(), st.size());
    while (lo < n && old[lo] == st[lo]) ++lo;
    size_t tail = 0;
    while (tail < n - lo && old[old.size() - 1 - tail] == st[st.size() - 1 - tail]) ++tail;
    d.style->replace(static_cast<int>(lo), static_cast<int>(old.size() - tail),
                     st.substr(lo, st.size() - tail - lo).c_str());
    int a = static_cast<int>(lo), b = static_cast<int>(st.size() - tail);
    if (redisplay) {
      d.editor->redisplay_range(d.text->utf8_align(a), b);
      d.editor->redraw();
    } else {
      d.style->select(a, b);
    }
  }

  static void modifiedCb(int pos, int inserted, int deleted, int, const char *, void *data) {
    if (inserted == 0 && deleted == 0) return;
    Doc &d = *static_cast<Doc *>(data);
    App &app = *instance;
    d.style->unselect();
    // keep the style buffer the same length, then lex everything again
    d.style->replace(pos, pos + deleted, std::string(static_cast<size_t>(inserted), 'A').c_str());
    bool was = d.modified;
    d.modified = true;
    if (d.text->length() == static_cast<int>(d.saved.size())) {
      char *t = d.text->text();
      d.modified = d.saved != t;
      free(t);
    }
    ++d.rev;
    app.highlight(d, false);
    app.updateLineNumberWidth(d);
    if (was != d.modified) app.updateLabels();
    app.scheduleCheck();
    app.updateStatus();
  }

  // ---------------------------------------------------------- Syntax checking
  static void checkTimer(void *p) { static_cast<App *>(p)->runCheck(); }

  void scheduleCheck() {
    checker.cancel(); // results for old content are void immediately
    Fl::remove_timeout(checkTimer, this);
    Fl::add_timeout(0.8, checkTimer, this);
  }

  void runCheck() {
    Fl::remove_timeout(checkTimer, this);
    Doc *d = current();
    if (!d) return;
    if (!isCFile(d->path)) {
      d->diags.clear();
      d->checkNote = "Not a C file; syntax check skipped";
      d->checkedRev = d->rev;
      refreshProblems();
      return;
    }
    fs::path compiler = findProgram("gcc");
    if (compiler.empty()) compiler = findProgram("clang");
    if (compiler.empty()) {
      d->diags.clear();
      d->checkNote = "gcc/clang not found; install one and add it to PATH (editing still works)";
      d->checkedRev = d->rev;
      highlight(*d, true);
      refreshProblems();
      return;
    }
    CheckJob job;
    job.docId = d->id;
    job.rev = d->rev;
    job.compiler = compiler;
    job.dir = d->path.empty() ? workspace : d->path.parent_path();
    char *t = d->text->text();
    job.source = t;
    free(t);
    d->checkNote = "Checking...";
    checker.submit(std::move(job));
    updateStatus();
  }

  static void resultsReady(void *) {
    App &app = *instance;
    for (CheckResult &r : app.checker.take()) {
      Doc *d = app.byId(r.docId);
      if (!d || r.gen != app.checker.latest || r.rev != d->rev) continue;
      d->diags = std::move(r.diags);
      d->checkNote = r.failure;
      d->checkedRev = d->rev;
      app.highlight(*d, true);
      if (d == app.current()) app.refreshProblems();
    }
  }

  void refreshProblems() {
    Fl_Hold_Browser *b = body->problems;
    b->clear();
    shown.clear();
    Doc *d = current();
    b->add("@b@.Severity\t@b@.Line\t@b@.Col\t@b@.Message");
    int errors = 0, warnings = 0;
    if (d) {
      if (!d->checkNote.empty() && d->checkNote != "Checking...")
        b->add(("@.Info\t\t\t@." + d->checkNote).c_str());
      else
        for (const Diag &g : d->diags) {
          const char *level = g.level == Level::Error ? "Error" : g.level == Level::Warning ? "Warning" : "Note";
          int color = g.level == Level::Error ? FL_RED : g.level == Level::Warning ? fl_rgb_color(150, 90, 0) : FL_FOREGROUND_COLOR;
          std::string msg = g.message;
          std::replace(msg.begin(), msg.end(), '\t', ' ');
          if (!g.file.empty()) msg = "[" + u8(g.file.filename()) + "] " + msg;
          std::string row = "@C" + std::to_string(color) + "@." + level + "\t@." +
                            (g.line ? std::to_string(g.line) : "") + "\t@." +
                            (g.col ? std::to_string(g.col) : "") + "\t@." + msg;
          b->add(row.c_str());
          shown.push_back(g);
          if (g.level == Level::Error) ++errors;
          if (g.level == Level::Warning) ++warnings;
        }
    }
    std::string title = std::string(body->collapsed ? "[+]" : "[-]") + " Problems (errors: " +
                        std::to_string(errors) + ", warnings: " + std::to_string(warnings) + ")";
    body->header->copy_label(title.c_str());
    body->header->redraw();
    if (d) d->editor->redraw();
    updateStatus();
  }

  void problemClicked() {
    int i = body->problems->value() - 2; // row 1 is the header
    if (i < 0 || i >= static_cast<int>(shown.size())) return;
    Diag g = shown[i];
    if (!g.file.empty() && !openFile(g.file)) return;
    Doc *d = current();
    if (!d || g.line < 1) return;
    jumpTo(*d, g.line, g.col);
  }

  void jumpTo(Doc &d, int line, int col) {
    int start = d.text->skip_lines(0, line - 1);
    int end = d.text->line_end(start);
    int pos = std::min(end, start + std::max(0, col - 1));
    pos = d.text->utf8_align(pos);
    d.text->unselect();
    d.editor->insert_position(pos);
    d.editor->show_insert_position();
    d.editor->take_focus();
    updateStatus();
  }

  void togglePanel() {
    body->collapsed = !body->collapsed;
    setToggle(CMD_PANEL, !body->collapsed);
    body->layout();
    refreshProblems();
  }

  // ---------------------------------------------------------- Status and tabs
  void updateStatus() {
    Doc *d = current();
    if (!d) {
      stPos->copy_label("Ln -, Col -");
      stEnc->copy_label("UTF-8");
      stMod->copy_label("-");
      stCheck->copy_label(escLabel("Workspace: " + u8(workspace)).c_str());
    } else {
      // the cursor may be out of range during a modify callback, so clamp it
      int pos = std::max(0, std::min(d->editor->insert_position(), d->text->length()));
      pos = d->text->utf8_align(pos);
      int start = d->text->line_start(pos);
      int line = d->text->count_lines(0, start) + 1, col = 1;
      for (int p = start; p < pos; p = d->text->next_char(p)) ++col;
      stPos->copy_label(("Ln " + std::to_string(line) + ", Col " + std::to_string(col)).c_str());
      std::string enc = d->bom ? "UTF-8 BOM" : "UTF-8";
      enc += d->mixed ? " | Mixed EOL" : d->crlf ? " | CRLF" : " | LF";
      stEnc->copy_label(enc.c_str());
      stMod->copy_label(d->modified ? "Modified" : "Unmodified");
      std::string check;
      if (d->checkNote == "Checking...") check = d->checkNote;
      else if (d->checkedRev != d->rev) check = "Check pending...";
      else if (!d->checkNote.empty()) check = d->checkNote;
      else {
        int e = 0, w = 0;
        for (const Diag &g : d->diags) {
          e += g.level == Level::Error;
          w += g.level == Level::Warning;
        }
        check = e || w ? "Errors: " + std::to_string(e) + ", warnings: " + std::to_string(w) : "No problems";
      }
      stCheck->copy_label(escLabel(check).c_str());
    }
    status->redraw();
  }

  void updateLabels() {
    std::map<std::string, int> count;
    for (auto &d : docs) ++count[d->name()];
    for (auto &d : docs) {
      std::string label = d->name();
      if (count[label] > 1 && !d->path.empty())
        label += " (" + u8(d->path.parent_path().filename()) + ")";
      if (d->modified) label += " *";
      d->page->copy_label(escLabel(label).c_str());
      d->page->copy_tooltip(d->path.empty() ? d->untitled.c_str() : u8(d->path).c_str());
      d->editor->tooltip(""); // the tooltip is meant for the tab only
    }
    body->tabs->redraw();
    Doc *c = current();
    std::string title = c ? c->name() + (c->modified ? " *" : "") + " - C Editor" : "C Editor";
    win->copy_label(title.c_str());
  }

  void refreshAll() {
    if (docs.empty()) {
      body->tabs->hide();
      body->welcome->show();
    } else {
      body->welcome->hide();
      body->tabs->show();
    }
    updateLabels();
    refreshProblems();
    win->redraw();
  }

  static void error(const char *title, const std::string &msg) {
    fl_message_title(title);
    fl_alert("%s", escLabel(msg).c_str());
  }

  // ---------------------------------------------------------- Directory tree
  void forgetChildren(Fl_Tree_Item *it) {
    for (int i = 0; i < it->children(); ++i) {
      forgetChildren(it->child(i));
      nodes.erase(it->child(i));
    }
  }

  void populate(Fl_Tree_Item *item) {
    Node &node = nodes[item];
    Fl_Tree *tree = body->tree;
    forgetChildren(item);
    tree->clear_children(item);
    node.loaded = true;
    struct E { std::string name, key; fs::path path; bool dir; };
    std::vector<E> entries;
    std::error_code ec;
    fs::directory_iterator it(node.path, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      std::string name = u8(it->path().filename());
      entries.push_back({name, lowerAscii(name), it->path(), it->is_directory(e2)});
    }
    if (ec) tree->add(item, ("(unreadable: " + ec.message() + ")").c_str());
    std::sort(entries.begin(), entries.end(), [](const E &a, const E &b) {
      if (a.dir != b.dir) return a.dir;
      if (a.key != b.key) return a.key < b.key;
      return a.name < b.name;
    });
    for (const E &e : entries) {
      Fl_Tree_Item *child = tree->add(item, e.name.c_str());
      nodes[child] = {e.path, e.dir, false};
      if (e.dir) {
        tree->add(child, "..."); // placeholder; read when expanded
        tree->close(child, 0);
      }
    }
    tree->redraw();
  }

  void collectOpen(Fl_Tree_Item *it, std::set<std::string> &open) {
    auto n = nodes.find(it);
    if (n != nodes.end() && n->second.dir && it->is_open()) open.insert(u8(n->second.path));
    for (int i = 0; i < it->children(); ++i) collectOpen(it->child(i), open);
  }

  void restoreOpen(Fl_Tree_Item *it, const std::set<std::string> &open) {
    for (int i = 0; i < it->children(); ++i) {
      Fl_Tree_Item *c = it->child(i);
      auto n = nodes.find(c);
      if (n != nodes.end() && n->second.dir && open.count(u8(n->second.path))) {
        populate(c);
        body->tree->open(c, 0);
        restoreOpen(c, open);
      }
    }
  }

  void loadTree(const std::set<std::string> &open) {
    Fl_Tree *tree = body->tree;
    tree->clear();
    nodes.clear();
    std::string name = u8(workspace.filename());
    if (name.empty()) name = u8(workspace);
    Fl_Tree_Item *root = tree->add("root");
    tree->root_label(name.c_str());
    // use the real root node for the workspace
    tree->remove(root);
    root = tree->root();
    nodes[root] = {workspace, true, false};
    populate(root);
    restoreOpen(root, open);
    tree->redraw();
  }

  void refreshTree() {
    std::set<std::string> open;
    if (body->tree->root()) collectOpen(body->tree->root(), open);
    int scroll = body->tree->vposition();
    loadTree(open);
    body->tree->vposition(scroll);
  }

  void activate(Fl_Tree_Item *item, bool toggleDir) {
    auto n = nodes.find(item);
    if (n == nodes.end()) return;
    if (n->second.dir) {
      if (toggleDir) body->tree->open_toggle(item, 1);
    } else {
      fs::path p = n->second.path;
      openFile(p);
    }
  }

  void treeEvent() {
    Fl_Tree *tree = body->tree;
    Fl_Tree_Item *item = tree->callback_item();
    if (!item) return;
    switch (tree->callback_reason()) {
      case FL_TREE_REASON_OPENED: {
        auto n = nodes.find(item);
        if (n != nodes.end() && !n->second.loaded) populate(item);
        break;
      }
      case FL_TREE_REASON_SELECTED:
      case FL_TREE_REASON_RESELECTED:
        if (Fl::event() != FL_KEYBOARD) activate(item, true);
        break;
      default: break;
    }
  }

  bool setWorkspace(const fs::path &p) {
    std::error_code ec;
    fs::path abs = fs::canonical(p, ec);
    if (ec || !fs::is_directory(abs, ec)) {
      error("Cannot open workspace", u8(p) + "\nNot an accessible directory");
      return false;
    }
    workspace = abs;
    loadTree({});
    updateStatus();
    return true;
  }

  void chooseWorkspace() {
    Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
    fc.title("Open Workspace");
    std::string dir = u8(workspace);
    fc.directory(dir.c_str());
    int r = fc.show();
    if (r < 0) error("Open failed", fc.errmsg());
    if (r != 0) return;
    fs::path p = fromU8(fc.filename());
    std::error_code ec;
    if (!fs::is_directory(p, ec)) { error("Cannot open workspace", u8(p)); return; }
    if (closeAll()) setWorkspace(p);
  }

  // ---------------------------------------------------------- Find / replace / go to line
  void buildFindDialog() {
    Fl_Group::current(nullptr);
    findWin = new Fl_Double_Window(460, 156, "Find");
    findIn = new Fl_Input(110, 10, 340, 28, "Find:");
    replIn = new Fl_Input(110, 44, 340, 28, "Replace with:");
    findCase = new Fl_Check_Button(110, 78, 110, 24, "Match case");
    findMsg = new Fl_Box(200, 78, 250, 24);
    findMsg->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto *next = new Fl_Return_Button(10, 114, 100, 30, "Next");
    auto *prev = new Fl_Button(120, 114, 100, 30, "Previous");
    replOne = new Fl_Button(230, 114, 100, 30, "Replace");
    replAll = new Fl_Button(340, 114, 110, 30, "Replace All");
    findWin->end();
    findWin->set_non_modal();
    next->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(true); }, this);
    prev->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->find(false); }, this);
    replOne->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceOne(); }, this);
    replAll->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->replaceAll(); }, this);
  }

  void showFind(bool replace) {
    Doc *d = current();
    if (d && d->text->selected()) {
      char *s = d->text->selection_text();
      if (!std::strchr(s, '\n')) findIn->value(s);
      free(s);
    }
    for (Fl_Widget *w : {static_cast<Fl_Widget *>(replIn), static_cast<Fl_Widget *>(replOne),
                         static_cast<Fl_Widget *>(replAll)}) {
      if (replace) w->show();
      else w->hide();
    }
    findWin->label(replace ? "Replace" : "Find");
    findMsg->label("");
    if (!findWin->shown()) findWin->position(win->x() + win->w() - 490, win->y() + 70);
    findWin->show();
    findIn->take_focus();
    findIn->insert_position(findIn->size(), 0);
    findWin->redraw();
  }

  // Text copy used for matching (case-insensitive folds ASCII only, byte length unchanged)
  std::string searchable(const char *s) {
    return findCase->value() ? std::string(s) : lowerAscii(s);
  }
  std::string docText(Doc &d) {
    char *t = d.text->text();
    std::string s = t;
    free(t);
    return s;
  }

  bool find(bool forward) {
    Doc *d = current();
    std::string needle = searchable(findIn->value());
    if (!d || needle.empty()) return false;
    std::string hay = searchable(docText(*d).c_str());
    int a = 0, b = 0;
    bool sel = d->text->selection_position(&a, &b) != 0;
    size_t cur = static_cast<size_t>(d->editor->insert_position());
    size_t at;
    bool wrapped = false;
    if (forward) {
      at = hay.find(needle, sel ? static_cast<size_t>(b) : cur);
      if (at == std::string::npos) { at = hay.find(needle); wrapped = true; }
    } else {
      size_t from = sel ? static_cast<size_t>(a) : cur;
      at = from == 0 ? std::string::npos : hay.rfind(needle, from - 1);
      if (at == std::string::npos) { at = hay.rfind(needle); wrapped = true; }
    }
    if (at == std::string::npos) {
      findMsg->label("Not found");
      findWin->redraw();
      return false;
    }
    int s = static_cast<int>(at), e = static_cast<int>(at + needle.size());
    d->text->select(s, e);
    d->editor->insert_position(e);
    d->editor->show_insert_position();
    findMsg->label(wrapped ? "Search wrapped around" : "");
    findWin->redraw();
    updateStatus();
    return true;
  }

  void replaceOne() {
    Doc *d = current();
    if (!d) return;
    std::string needle = searchable(findIn->value());
    int a = 0, b = 0;
    if (d->text->selection_position(&a, &b)) {
      char *s = d->text->selection_text();
      bool match = searchable(s) == needle;
      free(s);
      if (match) {
        std::string r = replIn->value();
        d->text->replace(a, b, r.c_str());
        d->text->unselect();
        d->editor->insert_position(a + static_cast<int>(r.size()));
      }
    }
    find(true);
    updateStatus();
  }

  void replaceAll() {
    Doc *d = current();
    std::string needle = searchable(findIn->value());
    if (!d || needle.empty()) return;
    std::string text = docText(*d), hay = searchable(text.c_str()), repl = replIn->value();
    size_t first = hay.find(needle);
    int count = 0;
    if (first != std::string::npos) {
      std::string out;
      size_t pos = first, last = first, at;
      while ((at = hay.find(needle, pos)) != std::string::npos) {
        out.append(text, pos, at - pos);
        out += repl;
        pos = last = at + needle.size();
        ++count;
      }
      // replace the whole span at once so one undo restores it
      d->text->unselect();
      d->text->replace(static_cast<int>(first), static_cast<int>(last), out.c_str());
      d->editor->insert_position(static_cast<int>(first + out.size()));
      d->editor->show_insert_position();
    }
    static char msg[64];
    std::snprintf(msg, sizeof msg, "Replaced: %d", count);
    findMsg->label(msg);
    findWin->redraw();
    updateStatus();
  }

  void gotoLine() {
    Doc *d = current();
    if (!d) return;
    int max = d->text->count_lines(0, d->text->length()) + 1;
    fl_message_title("Go to Line");
    const char *s = fl_input("Line number (1 - %d):", "", max);
    if (!s) return;
    char *end = nullptr;
    long n = std::strtol(s, &end, 10);
    if (end == s || *end || n < 1) {
      error("Go to Line", "Please enter a valid line number.");
      return;
    }
    jumpTo(*d, static_cast<int>(std::min<long>(n, max)), 1);
  }

  static App *instance;
};

App *App::instance = nullptr;

void App::menuCb(Fl_Widget *, void *data) {
  instance->command(static_cast<Cmd>(reinterpret_cast<intptr_t>(data)));
}

static void statusChanged() {
  if (App::instance) App::instance->updateStatus();
}

static bool currentDocDiags(const Editor *ed, const std::vector<Diag> *&out) {
  if (!App::instance) return false;
  for (auto &d : App::instance->docs)
    if (d->editor == ed) {
      out = &d->diags;
      return true;
    }
  return false;
}

static bool appKey() {
  App *app = App::instance;
  if (!app) return false;
  int key = Fl::event_key();
  bool ctrl = Fl::event_ctrl() != 0, alt = Fl::event_alt() != 0, shift = Fl::event_shift() != 0;
  if (ctrl && !alt) {
    if (key == FL_Tab || key == 0xfe20 /* ISO_Left_Tab */) {
      app->command(shift ? CMD_PREV_TAB : CMD_NEXT_TAB);
      return true;
    }
    if (key == '=' || key == '+' || key == FL_KP + '+') { app->command(CMD_ZOOM_IN); return true; }
    if (key == '-' || key == FL_KP + '-') { app->command(CMD_ZOOM_OUT); return true; }
    if (key == '0' || key == FL_KP + '0') { app->command(CMD_ZOOM_RESET); return true; }
  }
  if (ctrl || alt || (key > FL_F && key <= FL_F_Last))
    return app->menu->handle(FL_SHORTCUT) != 0;
  return false;
}

// ============================================================ Entry point
int main(int argc, char **argv) {
  std::string arg;
#ifdef _WIN32
  (void)argc;
  (void)argv;
  int wargc = 0;
  if (LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
    if (wargc > 1) arg = narrow(wargv[1]);
    LocalFree(wargv);
  }
  _wputenv(L"LC_MESSAGES=C"); // inherited by child processes: fixed diagnostic language
  _wputenv(L"LANGUAGE=en");
#else
  if (argc > 1) arg = argv[1];
  signal(SIGPIPE, SIG_IGN);
#endif

  Fl::scheme("base");
  Fl::background(232, 232, 232);
  Fl::background2(255, 255, 255);
  Fl::foreground(16, 16, 16);
  Fl::set_color(FL_SELECTION_COLOR, 30, 80, 150);
  Fl::keyboard_screen_scaling(0); // Ctrl +/-/0 change the font size, not the GUI scale
  Fl::lock(); // enable multithreading support (Fl::awake)

  static App app;
  App::instance = &app;
  app.build();

  std::error_code ec;
  fs::path start = arg.empty() ? fs::current_path(ec) : fromU8(arg);
  app.win->show();
  if (!app.setWorkspace(start)) app.setWorkspace(fs::current_path(ec));
  app.checker.start(App::resultsReady);

  int rc = Fl::run();
  app.checker.stop();
  return rc;
}
