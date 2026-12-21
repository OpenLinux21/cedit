#include "language.hpp"

#include "clangd_session.hpp"

#include <clang-c/Index.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

std::string clangStyles(const SourceSnapshot &snapshot, CXIndex index);

SourceLanguage sourceLanguage(const fs::path &path) {
  if (path.empty()) return SourceLanguage::C;
  const auto extension = u8(path.extension());
  const auto lower = lowerAscii(extension);
  if (lower == ".c" && extension != ".C") return SourceLanguage::C;
  if (lower == ".h" && extension != ".H") return SourceLanguage::C;
  if (lower == ".c" || lower == ".h" || lower == ".cc" || lower == ".cpp" || lower == ".cxx" ||
      lower == ".c++" || lower == ".hh" || lower == ".hpp" || lower == ".hxx" || lower == ".h++" ||
      lower == ".ipp" || lower == ".inl" || lower == ".ixx" || lower == ".cppm")
    return SourceLanguage::Cpp;
  return SourceLanguage::None;
}

struct LanguageAnalysis::State {
  struct Workspace { fs::path root, database; };
  std::mutex mutex;
  std::condition_variable changed;
  bool stopped = false;
  std::function<void()> wake;
  std::optional<Workspace> newWorkspace;
  std::optional<SourceSnapshot> pending;
  std::set<int> closed;
  std::vector<AnalysisResult> results;
  std::thread thread;

  explicit State(std::function<void()> wake) : wake(std::move(wake)), thread([this] { run(); }) {}

  void deliver(std::vector<AnalysisResult> output) {
    if (output.empty()) return;
    bool signalUi = false;
    {
      std::lock_guard lock(mutex);
      if (stopped || newWorkspace) return;
      const bool wasEmpty = results.empty();
      for (auto &item : output)
        if (!closed.count(item.id)) results.push_back(std::move(item));
      signalUi = wasEmpty && !results.empty();
    }
    if (signalUi && wake) wake();
  }

  void run() {
    std::unique_ptr<ClangdSession> clangd;
    CXIndex index = nullptr;
    for (;;) {
      std::optional<Workspace> workspace;
      std::optional<SourceSnapshot> snapshot;
      std::set<int> closing;
      {
        std::unique_lock lock(mutex);
        auto ready = [&] { return stopped || newWorkspace || pending || !closed.empty(); };
        if (clangd && clangd->needsPolling()) changed.wait_for(lock, std::chrono::milliseconds(40), ready);
        else changed.wait(lock, ready);
        if (stopped) break;
        workspace = std::exchange(newWorkspace, std::nullopt);
        snapshot = std::exchange(pending, std::nullopt);
        closing.swap(closed);
      }
      if (workspace)
        clangd = std::make_unique<ClangdSession>(std::move(workspace->root), std::move(workspace->database));
      if (!clangd) continue;
      for (int id : closing) clangd->close(id);
      if (snapshot && snapshot->language != SourceLanguage::None) {
        AnalysisResult coloring{snapshot->id, snapshot->revision, {}, {}, AnalysisStatus::Pending, true};
        constexpr size_t coloringLimit = 1024 * 1024;
        if (snapshot->text.size() <= coloringLimit) {
          if (!index) index = clang_createIndex(1, 0);
          coloring.styles = clangStyles(*snapshot, index);
        }
        std::vector<AnalysisResult> styles;
        styles.push_back(std::move(coloring));
        deliver(std::move(styles));
        clangd->update(std::move(*snapshot));
      }
      deliver(clangd->poll());
    }
    clangd.reset();
    if (index) clang_disposeIndex(index);
  }
};

LanguageAnalysis::LanguageAnalysis(std::function<void()> wake)
    : state(std::make_unique<State>(std::move(wake))) {}

LanguageAnalysis::~LanguageAnalysis() { stop(); }

void LanguageAnalysis::workspace(fs::path root, fs::path compilationDirectory) {
  {
    std::lock_guard lock(state->mutex);
    state->newWorkspace = State::Workspace{std::move(root), std::move(compilationDirectory)};
    state->pending.reset();
    state->results.clear();
  }
  state->changed.notify_one();
}

void LanguageAnalysis::analyze(SourceSnapshot snapshot) {
  {
    std::lock_guard lock(state->mutex);
    state->pending = std::move(snapshot);
  }
  state->changed.notify_one();
}

void LanguageAnalysis::close(int id) {
  {
    std::lock_guard lock(state->mutex);
    state->closed.insert(id);
    if (state->pending && state->pending->id == id) state->pending.reset();
  }
  state->changed.notify_one();
}

std::vector<AnalysisResult> LanguageAnalysis::take() {
  std::lock_guard lock(state->mutex);
  return std::exchange(state->results, {});
}

void LanguageAnalysis::stop() {
  {
    std::lock_guard lock(state->mutex);
    state->stopped = true;
  }
  state->changed.notify_one();
  if (state->thread.joinable()) state->thread.join();
}
