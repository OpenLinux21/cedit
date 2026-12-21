#include "native_files.hpp"
#include "i18n.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

FILE *openTemporaryFile(const fs::path &target, fs::path &temporary) {
  auto name = u8(target) + ".tmp-XXXXXX";
  const int fd = mkstemp(name.data());
  if (fd < 0) return nullptr;
  temporary = fromU8(name);
  FILE *file = fdopen(fd, "wb");
  if (!file) {
    const auto error = errno;
    close(fd);
    errno = error;
  }
  return file;
}

bool syncFile(FILE *file) { return fsync(fileno(file)) == 0; }

bool replaceFile(const fs::path &temporary, const fs::path &target, std::string &error) {
  if (std::rename(temporary.c_str(), target.c_str()) == 0) return true;
  error = message("Cannot replace target file: {0}", {std::strerror(errno)});
  return false;
}

fs::path userDirectory(bool state) {
  const auto *xdg = std::getenv(state ? "XDG_STATE_HOME" : "XDG_CONFIG_HOME");
  const auto directory = xdg ? fromU8(xdg) : fs::path{};
  if (directory.is_absolute()) return directory / "cedit";
  const auto *home = std::getenv("HOME");
  const auto path = home ? fromU8(home) : fs::path{};
  return path.is_absolute() ? path / (state ? ".local/state" : ".config") / "cedit" : fs::path{};
}
