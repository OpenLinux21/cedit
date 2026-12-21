#include "workspace_native.hpp"

#include <windows.h>
#include <shellapi.h>

namespace workspace_files {

std::error_code createEmpty(const fs::path &path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {static_cast<int>(GetLastError()), std::system_category()};
  CloseHandle(file);
  return {};
}

std::error_code moveExclusive(const fs::path &source, const fs::path &target) {
  if (MoveFileExW(source.c_str(), target.c_str(), 0)) return {};
  return {static_cast<int>(GetLastError()), std::system_category()};
}

bool isDirectoryLink(const fs::path &path) {
  const auto attrs = GetFileAttributesW(path.c_str());
  constexpr DWORD flags = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT;
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & flags) == flags;
}

std::error_code reveal(const fs::path &path) {
  std::error_code error;
  const bool directory = fs::is_directory(path, error);
  if (error) return error;
  const auto arguments = L"/select,\"" + path.native() + L"\"";
  const auto result = directory
      ? ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)
      : ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(result) > 32) return {};
  return std::make_error_code(std::errc::io_error);
}

}
