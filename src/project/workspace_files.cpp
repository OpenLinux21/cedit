#include "workspace_files.hpp"
#include "git_status.hpp"
#include "workspace_native.hpp"

#include <uv.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace workspace_files {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

Listing list(const fs::path &directory) {
  Listing listing;
  fs::directory_iterator item(directory, listing.error), end;
  for (; !listing.error && item != end; item.increment(listing.error)) {
    std::error_code statusError;
    const auto status = item->symlink_status(statusError);
    auto name = u8(item->path().filename());
    listing.entries.push_back({item->path(), name, lowerAscii(name),
                               fs::is_directory(status) && !isDirectoryLink(item->path())});
  }
  std::sort(listing.entries.begin(), listing.entries.end(), [](const Entry &a, const Entry &b) {
    if (a.directory != b.directory) return a.directory;
    if (a.sortKey != b.sortKey) return a.sortKey < b.sortKey;
    return a.name < b.name;
  });
  return listing;
}
}

FileIndex indexFiles(const fs::path &root, const std::atomic<bool> &cancel) {
  constexpr size_t limit = 50000;
  FileIndex index;
  if (const auto files = project::listGitFiles(root, cancel, index.incomplete)) {
    std::set<fs::path> paths;
    for (size_t first = 0; first < files->size() && !cancel;) {
      const auto end = files->find('\0', first);
      if (end == files->npos) { index.incomplete = true; break; }
      const auto path = root / fromU8(files->substr(first, end - first));
      first = end + 1;
      std::error_code status;
      if (!fs::is_regular_file(path, status)) continue;
      if (paths.size() == limit && !paths.contains(path)) { index.incomplete = true; break; }
      paths.insert(path);
    }
    index.paths.assign(paths.begin(), paths.end());
  } else if (!cancel) {
    std::error_code error;
    for (auto directory = root; !directory.empty(); directory = directory.parent_path()) {
      if (fs::exists(directory / ".git", error)) { index.incomplete = true; break; }
      if (directory == directory.root_path()) break;
    }
    error.clear();
    fs::recursive_directory_iterator item(root, fs::directory_options::skip_permission_denied, error), end;
    for (size_t visited = 0; !cancel && !error && item != end; item.increment(error), ++visited) {
      if (visited == limit) { index.incomplete = true; break; }
      std::error_code status;
      const auto &path = item->path();
      if (item->is_directory(status)) {
        const auto name = u8(path.filename());
        if (name == ".git" || name == ".cache" || name == ".cedit" || name == "build" ||
            name.starts_with("build-") || name.starts_with("cmake-build-") ||
            fs::exists(path / "CMakeCache.txt", status))
          item.disable_recursion_pending();
      } else if (item->is_regular_file(status)) {
        index.paths.push_back(path);
      }
    }
    index.incomplete |= static_cast<bool>(error);
    std::sort(index.paths.begin(), index.paths.end());
  }
  index.incomplete |= cancel.load();
  return index;
}

struct Monitor::State {
  struct Watch {
    uv_fs_event_t *handle = nullptr;
    bool dirty = true, failed = false;
    Clock::time_point retry{};
    unsigned long ticket = 0;
  };
  std::mutex mutex;
  std::condition_variable changed;
  std::map<fs::path, unsigned long> requested;
  std::map<fs::path, Listing> results;
  unsigned long sequence = 0;
  unsigned long lastSequence = 0; // worker only
  bool stopped = false;
  std::thread thread{[this] { run(); }};

  static void close(Watch &watch) {
    if (!watch.handle) return;
    uv_close(reinterpret_cast<uv_handle_t *>(watch.handle), [](uv_handle_t *handle) {
      delete reinterpret_cast<uv_fs_event_t *>(handle);
    });
    watch.handle = nullptr;
  }

  static void start(uv_loop_t &loop, Watch &watch, const fs::path &path) {
    auto handle = std::make_unique<uv_fs_event_t>();
    if (uv_fs_event_init(&loop, handle.get()) < 0) return;
    watch.handle = handle.release();
    watch.handle->data = &watch;
    if (uv_fs_event_start(watch.handle, [](uv_fs_event_t *handle, const char *, int events, int status) {
          auto &event = *static_cast<Watch *>(handle->data);
          event.dirty = true;
          event.failed = event.failed || status < 0 || (events & UV_RENAME);
        }, u8(path).c_str(), 0) < 0) close(watch);
  }

  void run() {
    uv_loop_t loop{};
    const bool native = uv_loop_init(&loop) == 0;
    std::map<fs::path, Watch> watches;
    for (;;) {
      std::map<fs::path, unsigned long> wanted;
      {
        std::unique_lock lock(mutex);
        const auto ready = [&] { return stopped || sequence != lastSequence; };
        if (watches.empty()) changed.wait(lock, ready);
        else changed.wait_for(lock, 75ms, ready);
        if (stopped) break;
        lastSequence = sequence;
        wanted = requested;
      }
      if (native) uv_run(&loop, UV_RUN_NOWAIT);
      for (auto it = watches.begin(); it != watches.end();) {
        if (wanted.count(it->first)) { ++it; continue; }
        close(it->second);
        it = watches.erase(it);
      }
      for (const auto &[directory, ticket] : wanted) {
        auto &watch = watches[directory];
        const auto now = Clock::now();
        if (!watch.dirty && watch.ticket == ticket && (watch.handle || now < watch.retry)) continue;
        if (watch.failed) close(watch);
        watch.dirty = watch.failed = false;
        watch.ticket = ticket;
        if (native && !watch.handle) start(loop, watch, directory);
        auto listing = list(directory);
        if (listing.error) close(watch);
        watch.retry = now + 2s;
        std::lock_guard lock(mutex);
        const auto current = requested.find(directory);
        if (current != requested.end() && current->second == ticket)
          results.insert_or_assign(directory, std::move(listing));
      }
    }
    if (native) {
      for (auto &[path, watch] : watches) close(watch);
      uv_run(&loop, UV_RUN_DEFAULT);
      uv_loop_close(&loop);
    }
  }

};

Monitor::Monitor() : state(std::make_unique<State>()) {}

Monitor::~Monitor() {
  {
    std::lock_guard lock(state->mutex);
    state->stopped = true;
  }
  state->changed.notify_one();
  state->thread.join();
}

void Monitor::refresh(const fs::path &directory) {
  {
    std::lock_guard lock(state->mutex);
    state->results.erase(directory);
    state->requested[directory] = ++state->sequence;
  }
  state->changed.notify_one();
}

void Monitor::forget(const fs::path &directory) {
  {
    std::lock_guard lock(state->mutex);
    state->results.erase(directory);
    state->requested.erase(directory);
    ++state->sequence;
  }
  state->changed.notify_one();
}

std::map<fs::path, Listing> Monitor::take() {
  std::lock_guard lock(state->mutex);
  return std::exchange(state->results, {});
}

bool validName(const std::string &name) {
  if (name.empty() || name == "." || name == ".." ||
      name.find_first_of("/\\") != name.npos ||
      std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
    return false;
#ifdef _WIN32
  if (name.find_first_of("<>:\"|?*") != name.npos || name.back() == '.' || name.back() == ' ') return false;
  auto stem = lowerAscii(name.substr(0, name.find('.')));
  const auto last = stem.find_last_not_of(' ');
  stem.resize(last == stem.npos ? 0 : last + 1);
  if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
      stem == "conin$" || stem == "conout$") return false;
  if (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) {
    const auto number = stem.substr(3);
    if ((number.size() == 1 && number[0] >= '0' && number[0] <= '9') ||
        number == "¹" || number == "²" || number == "³") return false;
  }
#endif
  return true;
}

fs::path relativeTo(const fs::path &path, const fs::path &entry) {
  if (path.empty() || entry.empty()) return {};
  const auto tail = path.lexically_relative(entry);
  return !tail.empty() && *tail.begin() != ".." ? tail : fs::path{};
}

namespace {
bool existsEntry(const fs::path &path, std::error_code &error) {
  const auto status = fs::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory) error.clear();
  return fs::exists(status);
}

// Keep links as links and never recurse into junctions or special files.
void copyEntry(const fs::path &source, const fs::path &target, std::error_code &error) {
  const auto status = fs::symlink_status(source, error);
  if (error) return;
  if (fs::is_symlink(status)) {
    fs::copy_symlink(source, target, error);
  } else if (fs::is_regular_file(status)) {
    fs::copy_file(source, target, fs::copy_options::none, error);
  } else if (fs::is_directory(status) && !isDirectoryLink(source)) {
    fs::create_directory(target, error);
    if (error) return;
    fs::directory_iterator item(source, error), end;
    for (; !error && item != end; item.increment(error)) {
      copyEntry(item->path(), target / item->path().filename(), error);
      if (error) return;
    }
    if (!error) fs::permissions(target, status.permissions(), error);
  } else {
    error = std::make_error_code(std::errc::operation_not_supported);
  }
}

void removeEntry(const fs::path &path, std::error_code &error) {
  const auto status = fs::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory) { error.clear(); return; }
  if (error) return;
  if (fs::is_directory(status) && !isDirectoryLink(path)) {
    // Close the iterator before removing the directory (particularly on Windows).
    {
      fs::directory_iterator item(path, error), end;
      for (; !error && item != end; item.increment(error)) {
        removeEntry(item->path(), error);
        if (error) return;
      }
    }
    if (error) return;
  }
  fs::remove(path, error);
}

bool caseAlias(const fs::path &source, const fs::path &target, std::error_code &error) {
  if (source.parent_path() != target.parent_path() || !fs::equivalent(source, target, error) || error)
    return false;
  // An exact second name (including a hard link) is a real conflict.
  fs::directory_iterator item(source.parent_path(), error), end;
  for (; !error && item != end; item.increment(error))
    if (item->path().filename() == target.filename()) return false;
  return !error;
}

fs::path stagingDirectory(const fs::path &parent, std::error_code &error) {
  static std::atomic<unsigned long> sequence{0};
  for (int attempt = 0; attempt < 32; ++attempt) {
    const auto name = ".cedit-copy-" + std::to_string(Clock::now().time_since_epoch().count()) +
                      "-" + std::to_string(++sequence);
    const auto path = parent / fromU8(name);
    if (fs::create_directory(path, error)) return path;
    if (error && error != std::errc::file_exists) return {};
  }
  error = std::make_error_code(std::errc::file_exists);
  return {};
}
}

Result perform(Action action, const fs::path &source, const fs::path &target) {
  Result result;
  auto &error = result.error;
  switch (action) {
    case Action::File: error = createEmpty(target); break;
    case Action::Directory:
      if (!fs::create_directory(target, error) && !error) error = std::make_error_code(std::errc::file_exists);
      break;
    case Action::Reveal: error = reveal(source); break;
    case Action::Delete:
      removeEntry(source, error);
      break;
    case Action::Move:
    case Action::Copy: {
      const auto physicalSource = fs::canonical(source.parent_path(), error) / source.filename();
      if (error) break;
      const auto physicalTarget = fs::canonical(target.parent_path(), error) / target.filename();
      if (error) break;
      const auto tail = relativeTo(physicalTarget, physicalSource);
      if (!tail.empty() && tail != ".") {
        error = std::make_error_code(std::errc::invalid_argument);
        break;
      }
      const bool occupied = existsEntry(target, error);
      if (error) break;
      const bool alias = occupied && action == Action::Move && caseAlias(source, target, error);
      if (error) break;
      if (occupied && !alias) {
        error = std::make_error_code(std::errc::file_exists);
        break;
      }
      if (action == Action::Move && !alias) {
        error = moveExclusive(source, target);
        if (!error) result.movedTo = target;
        break;
      }
      const auto staged = stagingDirectory(target.parent_path(), error);
      if (error) break;
      const auto entry = staged / "entry";
      if (action == Action::Copy) {
        copyEntry(source, entry, error);
        if (!error) error = moveExclusive(entry, target);
      } else {
        // A case-only rename on a case-insensitive volume needs a distinct intermediate name.
        error = moveExclusive(source, entry);
        if (!error) {
          error = moveExclusive(entry, target);
          if (!error) result.movedTo = target;
          if (error) {
            result.cleanupError = moveExclusive(entry, source);
            if (result.cleanupError) {
              result.recoveryPath = entry;
              result.movedTo = entry;
              break;
            }
          }
        }
      }
      removeEntry(staged, result.cleanupError);
      if (result.cleanupError) result.recoveryPath = staged;
      break;
    }
  }
  return result;
}

}
