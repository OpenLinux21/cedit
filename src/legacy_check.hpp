#pragma once
#include "file_io.hpp"
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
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

