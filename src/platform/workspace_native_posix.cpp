#include "workspace_native.hpp"

#include <FL/filename.H>
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

extern char **environ;

namespace workspace_files {

std::error_code createEmpty(const fs::path &path) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
  if (fd < 0) return {errno, std::generic_category()};
  // There are no writes to flush; the directory entry already exists.
  close(fd);
  return {};
}

std::error_code moveExclusive(const fs::path &source, const fs::path &target) {
#if defined(__linux__) && defined(SYS_renameat2)
  constexpr unsigned noReplace = 1; // RENAME_NOREPLACE
  if (syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), noReplace) == 0)
    return {};
  return {errno, std::generic_category()};
#else
  return std::make_error_code(std::errc::operation_not_supported);
#endif
}

bool isDirectoryLink(const fs::path &) { return false; } // symlink_status handles POSIX links

namespace {
bool launch(char *const args[]) {
  pid_t child;
  if (posix_spawnp(&child, args[0], nullptr, nullptr, args, environ) != 0) return false;
  int status = 0;
  pid_t done;
  do { done = waitpid(child, &status, 0); } while (done < 0 && errno == EINTR);
  return done == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string fileUri(const fs::path &path) {
  std::string uri = "file://";
  constexpr char hex[] = "0123456789ABCDEF";
  for (unsigned char ch : u8(path)) {
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      uri += static_cast<char>(ch);
    } else {
      uri += '%';
      uri += hex[ch >> 4];
      uri += hex[ch & 15];
    }
  }
  return uri;
}
}

std::error_code reveal(const fs::path &path) {
  std::error_code ec;
  const bool directory = fs::is_directory(path, ec);
  if (ec) return ec;
  if (!directory) {
    auto uris = "['" + fileUri(path) + "']";
    char program[] = "gdbus", call[] = "call", session[] = "--session";
    char dest[] = "--dest", service[] = "org.freedesktop.FileManager1";
    char object[] = "--object-path", objectPath[] = "/org/freedesktop/FileManager1";
    char method[] = "--method", show[] = "org.freedesktop.FileManager1.ShowItems", startup[] = "";
    char timeout[] = "--timeout", seconds[] = "2";
    char *args[]{program, call, session, timeout, seconds, dest, service, object, objectPath,
                 method, show, uris.data(), startup, nullptr};
    if (launch(args)) return {};
  }
  // FLTK's file URI launcher detaches xdg-open and reports an exec failure.
  auto uri = fileUri(directory ? path : path.parent_path());
  if (fl_open_uri(uri.c_str())) return {};
  return std::make_error_code(std::errc::operation_not_supported);
}

}
