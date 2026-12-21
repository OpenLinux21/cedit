#include "native_files.hpp"
#include "i18n.hpp"

#include <windows.h>
#include <io.h>
#include <process.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstdlib>
#include <utility>

FILE *openTemporaryFile(const fs::path &target, fs::path &temporary) {
  auto name = target;
  name += ".tmp-" + std::to_string(_getpid()) + "-" + std::to_string(GetTickCount64());
  const int fd = _wopen(name.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                        _S_IREAD | _S_IWRITE);
  if (fd < 0) return nullptr;
  temporary = std::move(name);
  FILE *file = _fdopen(fd, "wb");
  if (!file) {
    const auto error = errno;
    _close(fd);
    errno = error;
  }
  return file;
}

bool syncFile(FILE *file) { return _commit(_fileno(file)) == 0; }

bool replaceFile(const fs::path &temporary, const fs::path &target, std::string &error) {
  if (MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return true;
  error = message("Cannot replace target file (Windows error {0})", {std::to_string(GetLastError())});
  return false;
}

fs::path userDirectory(bool state) {
  for (const auto *name : {state ? L"XDG_STATE_HOME" : L"XDG_CONFIG_HOME",
                           state ? L"LOCALAPPDATA" : L"APPDATA"}) {
    const auto *value = _wgetenv(name);
    if (value && fs::path(value).is_absolute()) return fs::path(value) / "cedit";
  }
  const auto *value = _wgetenv(L"USERPROFILE");
  const fs::path home = value ? fs::path(value) : fs::path{};
  return home.is_absolute() ? home / (state ? ".local/state" : ".config") / "cedit" : fs::path{};
}
