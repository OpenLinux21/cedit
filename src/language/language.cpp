#include "language.hpp"

#include "clangd_session.hpp"
#include "clang_highlight.hpp"
#include "highlight.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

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

namespace {
void collectBrackets(const std::string &text, const std::string &styles, SourceStructure &structure) {
  struct Opening { char kind; int pos, line; };
  std::vector<Opening> open;
  std::vector<int> lines{0};
  for (int i = 0; i < static_cast<int>(text.size()); ++i) {
    if (text[i] == '\n') lines.push_back(i + 1);
    const auto style = styles[i];
    if (style == Comment || style == StringLiteral || style == CharacterLiteral || style == Preprocessor)
      continue;
    const char ch = text[i];
    if (ch == '(' || ch == '[' || ch == '{') {
      open.push_back({ch, i, static_cast<int>(lines.size()) - 1});
      continue;
    }
    const char expected = ch == ')' ? '(' : ch == ']' ? '[' : ch == '}' ? '{' : '\0';
    if (!expected || open.empty()) continue;
    if (open.back().kind != expected) {
      open.clear();
      continue;
    }
    const auto start = open.back();
    open.pop_back();
    structure.brackets.emplace_back(start.pos, i);
    structure.brackets.emplace_back(i, start.pos);
    if (ch == '}' && static_cast<int>(lines.size()) - start.line > 2)
      structure.folds.push_back({lines[start.line], lines[start.line + 1], lines.back()});
  }
  std::sort(structure.brackets.begin(), structure.brackets.end());
  std::sort(structure.folds.begin(), structure.folds.end(), [](const auto &a, const auto &b) {
    if (a.header != b.header) return a.header < b.header;
    return a.end > b.end;
  });
  const auto last = std::unique(structure.folds.begin(), structure.folds.end(), [](const auto &a, const auto &b) {
    return a.header == b.header;
  });
  structure.folds.erase(last, structure.folds.end());
}
}

struct LanguageAnalysis::State {
  struct Workspace { fs::path root, database; std::string configuration; };
  struct Lookup { SourceSnapshot snapshot; int position; unsigned long request; };
  std::mutex mutex;
  std::condition_variable changed;
  bool stopped = false;
  std::function<void()> wake;
  std::optional<Workspace> newWorkspace;
  std::optional<SourceSnapshot> pending;
  std::optional<Lookup> lookup;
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
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<ClangdSession> clangd;
    ClangHighlighter highlighter;
    CompilationIndex database;
    Workspace active;
    std::map<int, SourceSnapshot> open;
    std::map<int, std::optional<CompileCommand>> applied;
    auto nextCheck = Clock::now();
    auto parse = [&](const SourceSnapshot &snapshot) {
      const auto command = database.command(snapshot.path);
      applied[snapshot.id] = command;
      AnalysisResult coloring{snapshot.id, snapshot.revision, {}, {}, AnalysisStatus::Pending, true};
      constexpr size_t coloringLimit = 1024 * 1024;
      if (snapshot.text.size() <= coloringLimit) {
        std::vector<fs::path> includes;
        coloring.styles = highlighter.styles(snapshot, command, includes, coloring.structure.symbols);
        collectBrackets(snapshot.text, coloring.styles, coloring.structure);
        if (command) database.recordIncludes(snapshot.path, includes);
      }
      std::vector<AnalysisResult> styles;
      styles.push_back(std::move(coloring));
      deliver(std::move(styles));
      clangd->update(snapshot, command);
    };
    for (;;) {
      std::optional<Workspace> workspace;
      std::optional<SourceSnapshot> snapshot;
      std::optional<Lookup> definition;
      std::set<int> closing;
      {
        std::unique_lock lock(mutex);
        auto ready = [&] { return stopped || newWorkspace || pending || lookup || !closed.empty(); };
        if (clangd && clangd->needsPolling()) changed.wait_for(lock, 40ms, ready);
        else if (!open.empty()) changed.wait_until(lock, nextCheck, ready);
        else changed.wait(lock, ready);
        if (stopped) break;
        workspace = std::exchange(newWorkspace, std::nullopt);
        snapshot = std::exchange(pending, std::nullopt);
        definition = std::exchange(lookup, std::nullopt);
        closing.swap(closed);
      }
      if (workspace) {
        active = std::move(*workspace);
        database.workspace(active.root, active.database, active.configuration);
        highlighter.reset();
        clangd = std::make_unique<ClangdSession>(active.root, active.database);
        open.clear();
        applied.clear();
      }
      if (!clangd) continue;
      for (int id : closing) {
        open.erase(id);
        applied.erase(id);
        clangd->close(id);
      }
      // close() drops older pending snapshots. A snapshot queued after the
      // close can reopen the same editor ID at a new path.
      if (snapshot && snapshot->language == SourceLanguage::None)
        snapshot.reset();
      bool refreshed = false;
      const bool periodic = Clock::now() >= nextCheck;
      if (snapshot || definition || periodic) refreshed = database.refreshToolchain();
      if (snapshot) refreshed = database.refresh(snapshot->path) || refreshed;
      if (definition) refreshed = database.refresh(definition->snapshot.path) || refreshed;
      if (periodic) {
        nextCheck = Clock::now() + 750ms;
        for (const auto &[id, source] : open)
          refreshed = database.refresh(source.path) || refreshed;
      }
      // Re-create the overlay on a database update so removed entries cannot
      // survive and results from the previous clangd session are discarded.
      if (refreshed && !open.empty()) {
        clangd = std::make_unique<ClangdSession>(active.root, active.database);
        highlighter.reset();
        for (const auto &[id, source] : open) {
          if (!snapshot || snapshot->id != id) parse(source);
        }
      }
      if (snapshot) {
        const auto id = snapshot->id;
        parse(*snapshot);
        if (snapshot->text.size() <= 2 * 1024 * 1024) open[id] = std::move(*snapshot);
        else {
          open.erase(id);
          applied.erase(id);
        }
        // A newly parsed source may establish a better command for an open header.
        for (const auto &[otherId, source] : open) {
          if (otherId == id) continue;
          const auto previous = applied.find(otherId);
          const auto command = database.command(source.path);
          if (previous != applied.end() && command && (!previous->second || !(*previous->second == *command)))
            parse(source);
        }
      }
      if (definition) {
        const auto &source = definition->snapshot;
        const auto live = open.find(source.id);
        if (live == open.end() || live->second.revision <= source.revision) {
          if (live == open.end() || live->second.revision < source.revision) {
            parse(source);
            if (source.text.size() <= 2 * 1024 * 1024) open.insert_or_assign(source.id, source);
            else {
              open.erase(source.id);
              applied.erase(source.id);
            }
          }
          clangd->findDefinition(source, definition->position, definition->request);
        }
      }
      deliver(clangd->poll());
    }
    clangd.reset();
  }
};

LanguageAnalysis::LanguageAnalysis(std::function<void()> wake)
    : state(std::make_unique<State>(std::move(wake))) {}

LanguageAnalysis::~LanguageAnalysis() { stop(); }

void LanguageAnalysis::workspace(fs::path root, fs::path compilationDirectory, std::string configuration) {
  {
    std::lock_guard lock(state->mutex);
    state->newWorkspace = State::Workspace{std::move(root), std::move(compilationDirectory),
                                           std::move(configuration)};
    state->pending.reset();
    state->lookup.reset();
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

void LanguageAnalysis::findDefinition(SourceSnapshot snapshot, int position, unsigned long request) {
  {
    std::lock_guard lock(state->mutex);
    state->lookup = State::Lookup{std::move(snapshot), position, request};
  }
  state->changed.notify_one();
}

void LanguageAnalysis::close(int id) {
  {
    std::lock_guard lock(state->mutex);
    state->closed.insert(id);
    if (state->pending && state->pending->id == id) state->pending.reset();
    if (state->lookup && state->lookup->snapshot.id == id) state->lookup.reset();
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
