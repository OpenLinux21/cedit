#include "pty_process.hpp"

#include "i18n.hpp"

#include <FL/Fl.H>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <climits>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <pty.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace terminal {
namespace {

struct Account {
  std::string shell, home;
};

Account account() {
  passwd user{}, *result = nullptr;
  std::vector<char> buffer(4096);
  while (buffer.size() <= 65536) {
    const auto error = getpwuid_r(getuid(), &user, buffer.data(), buffer.size(), &result);
    if (!error && result) return {user.pw_shell, user.pw_dir};
    if (error != ERANGE) break;
    buffer.resize(buffer.size() * 2);
  }
  return {};
}

bool executableShell(const std::string &path) {
  std::error_code error;
  return !path.empty() && path.front() == '/' && path.find('\0') == path.npos &&
         std::filesystem::is_regular_file(path, error) && access(path.c_str(), X_OK) == 0;
}

winsize windowSize(TerminalSize size) {
  const auto word = [](int n) {
    return static_cast<unsigned short>(std::clamp(n, 0, static_cast<int>(USHRT_MAX)));
  };
  return {word(size.rows), word(size.columns), word(size.width), word(size.height)};
}

// Keep the leader unreaped while signaling this session so its ID cannot be reused.
// Scan by session ID because job-control shells put each pipeline in its own group.
void signalSession(pid_t leader, int signal) {
  auto *proc = opendir("/proc");
  if (proc) {
    while (const auto *entry = readdir(proc)) {
      pid_t candidate = 0;
      const auto *end = entry->d_name + std::strlen(entry->d_name);
      const auto parsed = std::from_chars(entry->d_name, end, candidate);
      if (parsed.ec != std::errc{} || parsed.ptr != end || candidate <= 0) continue;
      if (getsid(candidate) != leader) continue;
      const int handle = static_cast<int>(syscall(SYS_pidfd_open, candidate, 0));
      if (getsid(candidate) == leader) {
        if (handle >= 0) syscall(SYS_pidfd_send_signal, handle, signal, nullptr, 0);
        else kill(candidate, signal);
      }
      if (handle >= 0) close(handle);
    }
    closedir(proc);
  }
  kill(leader, signal); // also covers a child not yet inside login_tty()
}

bool validEnvKey(std::string_view key) {
  return !key.empty() && key.find('=') == key.npos && key.find('\0') == key.npos;
}

// Best-effort report from the forked child after execve or chdir failed. Nothing
// can recover there, so a partial or failed write just ends the attempt. Retries
// EINTR and partial writes. Uses only async-signal-safe calls, allocates nothing
// and never throws.
void writeBestEffort(int fd, const char *data, size_t size) noexcept {
  while (size > 0) {
    const ssize_t written = write(fd, data, size);
    if (written <= 0) {
      if (written < 0 && errno == EINTR) continue;
      return; // unrecoverable; the child _exit()s right after anyway
    }
    data += written;
    size -= static_cast<size_t>(written);
  }
}

} // namespace

std::filesystem::path userHome() {
  const auto *home = std::getenv("HOME");
  if (home && home[0] == '/') return home;
  const auto user = account();
  return user.home.empty() ? "/" : user.home;
}

std::vector<std::string> availableShells() {
  std::vector<std::string> result;
  std::ifstream shells("/etc/shells");
  for (std::string line; std::getline(shells, line);) {
    const auto first = line.find_first_not_of(" \t");
    if (first == line.npos || line[first] == '#') continue;
    auto shell = line.substr(first, line.find_first_of(" \t\r#", first) - first);
    if (executableShell(shell) && std::find(result.begin(), result.end(), shell) == result.end())
      result.push_back(std::move(shell));
  }
  if (result.empty()) result.emplace_back("/bin/sh");
  return result;
}

std::string PtyProcess::start(const TerminalSettings &settings, const std::filesystem::path &directory,
                              TerminalSize size, Output onOutput, Exit onExit) {
  auto shell = settings.shell;
  if (shell.empty()) {
    shell = account().shell;
    if (!executableShell(shell)) {
      const auto *fallback = std::getenv("SHELL");
      shell = fallback && executableShell(fallback) ? fallback : "/bin/sh";
    }
  }
  if (!executableShell(shell)) return tr("The shell path is not an executable file.");
  if (std::any_of(settings.arguments.begin(), settings.arguments.end(), [](const auto &argument) {
        return argument.find('\0') != argument.npos;
      })) return tr("Invalid shell argument.");

  std::map<std::string, std::string> environment;
  for (char **entry = environ; entry && *entry; ++entry) {
    std::string_view pair(*entry);
    const auto separator = pair.find('=');
    if (separator != pair.npos)
      environment.emplace(pair.substr(0, separator), pair.substr(separator + 1));
  }
  for (const auto &[key, value] : settings.environment)
    if (validEnvKey(key) && value.find('\0') == value.npos) environment[key] = value;
  environment["TERM"] = "xterm-256color";
  environment["COLORTERM"] = "truecolor";
  environment["SHELL"] = shell;
  environment["PWD"] = directory.native();
  environment.erase("LINES");
  environment.erase("COLUMNS");

  std::vector<std::string> envStrings;
  for (const auto &[key, value] : environment) envStrings.push_back(key + '=' + value);
  std::vector<char *> env, args{shell.data()};
  auto arguments = settings.arguments;
  for (auto &entry : envStrings) env.push_back(entry.data());
  for (auto &argument : arguments) args.push_back(argument.data());
  env.push_back(nullptr);
  args.push_back(nullptr);

  const auto *cwd = directory.c_str();
  const auto *program = shell.c_str();
  char **argv = args.data(), **envp = env.data();
  const auto maxFd = sysconf(_SC_OPEN_MAX);
  const auto dimensions = windowSize(size);
  sigset_t unblocked;
  sigemptyset(&unblocked);
  pid = forkpty(&master, nullptr, nullptr, &dimensions);
  if (pid == 0) {
    // The IDE is multithreaded. All allocations and environment work happened above.
    sigprocmask(SIG_SETMASK, &unblocked, nullptr);
    for (const int signal : {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGTERM, SIGCHLD,
                             SIGTSTP, SIGTTIN, SIGTTOU, SIGWINCH})
      ::signal(signal, SIG_DFL);
    termios tty{};
    if (tcgetattr(STDIN_FILENO, &tty) == 0) {
      tty.c_iflag |= IUTF8;
      tcsetattr(STDIN_FILENO, TCSANOW, &tty);
    }
    if (syscall(SYS_close_range, 3U, std::numeric_limits<unsigned>::max(), 0U) < 0)
      for (int fd = 3; fd < maxFd; ++fd) close(fd);
    if (chdir(cwd) == 0) {
      execve(program, argv, envp);
      constexpr char failure[] = "cedit: unable to execute shell\r\n";
      writeBestEffort(STDERR_FILENO, failure, sizeof failure - 1);
    } else {
      constexpr char failure[] = "cedit: unable to enter terminal directory\r\n";
      writeBestEffort(STDERR_FILENO, failure, sizeof failure - 1);
    }
    _exit(127);
  }
  if (pid < 0) return std::strerror(errno);
  if (fcntl(master, F_SETFL, O_NONBLOCK) < 0 || fcntl(master, F_SETFD, FD_CLOEXEC) < 0) {
    const std::string error = std::strerror(errno);
    stop();
    return error;
  }
  output = std::move(onOutput);
  exit = std::move(onExit);
  Fl::add_fd(master, FL_READ, ready, this);
  pidfd = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
  if (pidfd >= 0) Fl::add_fd(pidfd, FL_READ, childReady, this);
  else Fl::add_timeout(0.5, checkChild, this);
  return {};
}

PtyProcess::~PtyProcess() {
  detach();
  Fl::remove_timeout(finishStop, this);
  if (pid > 0) {
    signalSession(pid, SIGHUP);
    reap();
  }
}

void PtyProcess::ready(int, void *data) {
  auto &self = *static_cast<PtyProcess *>(data);
  self.writeInput();
  self.readOutput();
}

void PtyProcess::readOutput() {
  char buffer[8192];
  for (size_t readBytes = 0; !eof && readBytes < 32768;) {
    const auto count = read(master, buffer, sizeof buffer);
    if (count > 0) {
      readBytes += count;
      output({buffer, static_cast<size_t>(count)});
      continue;
    }
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && errno == EAGAIN && !exited) return;
    eof = true;
    Fl::remove_fd(master);
  }
  if (!exited) return;
  siginfo_t status{};
  waitid(P_PID, static_cast<id_t>(pid), &status, WEXITED | WNOHANG | WNOWAIT);
  auto notify = std::move(exit);
  stop();
  if (notify) notify(status.si_code == CLD_EXITED ? status.si_status : 128 + status.si_status);
}

bool PtyProcess::send(std::string_view bytes) {
  if (master < 0 || eof || exited || bytes.size() > 1024 * 1024 - pending.size()) return false;
  pending.append(bytes);
  writeInput();
  return true;
}

void PtyProcess::writeInput() {
  if (master < 0 || eof || exited) return;
  if (!pending.empty()) {
    const auto count = write(master, pending.data(), std::min(pending.size(), size_t{8192}));
    if (count > 0) pending.erase(0, count);
    else if (count < 0 && errno != EINTR && errno != EAGAIN) pending.clear();
  }
  if (!pending.empty() && !writing) Fl::add_fd(master, FL_WRITE, ready, this);
  if (pending.empty() && writing) Fl::remove_fd(master, FL_WRITE);
  writing = !pending.empty();
}

void PtyProcess::resize(TerminalSize size) {
  if (master < 0 || eof || exited) return;
  const auto dimensions = windowSize(size);
  ioctl(master, TIOCSWINSZ, &dimensions);
}

void PtyProcess::childReady(int, void *data) {
  static_cast<PtyProcess *>(data)->observeExit();
}

void PtyProcess::checkChild(void *data) {
  auto &self = *static_cast<PtyProcess *>(data);
  self.observeExit();
  if (!self.exited && self.pid > 0) Fl::repeat_timeout(0.5, checkChild, data);
}

void PtyProcess::observeExit() {
  siginfo_t status{};
  if (waitid(P_PID, static_cast<id_t>(pid), &status, WEXITED | WNOHANG | WNOWAIT) != 0 ||
      status.si_pid == 0) return;
  exited = true;
  if (pidfd >= 0) Fl::remove_fd(pidfd);
  Fl::remove_fd(master, FL_WRITE);
  readOutput();
}

void PtyProcess::detach() {
  Fl::remove_timeout(checkChild, this);
  if (pidfd >= 0) {
    Fl::remove_fd(pidfd);
    close(pidfd);
    pidfd = -1;
  }
  if (master >= 0) {
    Fl::remove_fd(master);
    close(master);
    master = -1;
  }
}

void PtyProcess::hangup() {
  signalSession(pid, SIGHUP);
  signalSession(pid, SIGCONT);
}

void PtyProcess::stop() {
  if (pid < 0 || Fl::has_timeout(finishStop, this)) return;
  hangup();
  detach();
  pending.clear();
  output = {};
  exit = {};
  Fl::add_timeout(0.25, finishStop, this);
}

void PtyProcess::finishStop(void *data) {
  auto &self = *static_cast<PtyProcess *>(data);
  signalSession(self.pid, SIGKILL);
  // SIGKILL delivery is asynchronous. Even here, never wait on the UI thread.
  const auto result = waitpid(self.pid, nullptr, WNOHANG);
  if (result == 0 || (result < 0 && errno == EINTR)) Fl::repeat_timeout(0.05, finishStop, data);
  else self.pid = -1;
}

void PtyProcess::reap() {
  signalSession(pid, SIGKILL);
  while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
  pid = -1;
}

} // namespace terminal
