#include "git_status.hpp"
#include "child_process.hpp"

#include <chrono>
#include <optional>
#include <thread>

namespace project {
namespace {
std::optional<std::string> git(const fs::path &workspace, std::vector<std::string> args,
                               size_t limit = 2 * 1024 * 1024, const std::atomic<bool> *cancel = nullptr,
                               bool *truncated = nullptr) {
  using namespace std::chrono_literals;
  args.insert(args.begin(), {"git", "--no-optional-locks", "-c", "core.fsmonitor=false"});
  ChildProcess process;
  ChildProcess::Options options;
  options.captureErrors = true;
  if (!process.start(args, workspace, options)) return {};
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  std::string output;
  do {
    output += process.poll();
    process.takeErrors();
    if ((cancel && *cancel) || std::chrono::steady_clock::now() >= deadline) {
      process.terminate(true);
      return {};
    }
    if (output.size() > limit) {
      process.terminate(true);
      if (!truncated) return {};
      *truncated = true;
      const auto last = output.rfind('\0', limit - 1);
      output.resize(last == output.npos ? 0 : last + 1);
      return output;
    }
    if (!process.finished()) std::this_thread::sleep_for(10ms);
  } while (!process.finished());
  const auto exit = process.exit();
  if (!exit || exit->code || exit->signal) return {};
  return output;
}

fs::path gitPath(const fs::path &workspace, const char *argument) {
  auto output = git(workspace, {"rev-parse", argument});
  if (!output || output->empty() || output->back() != '\n') return {};
  output->pop_back();
  return fromU8(*output);
}
}

std::optional<std::string> listGitFiles(const fs::path &workspace, const std::atomic<bool> &cancel, bool &truncated) {
  if (cancel) return {};
  return git(workspace, {"ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", "."},
             16 * 1024 * 1024, &cancel, &truncated);
}

GitStatus readGitStatus(const fs::path &workspace, const fs::path &knownRoot, const fs::path &knownMetadata) {
  GitStatus status;
  status.root = knownRoot.empty() ? gitPath(workspace, "--show-toplevel") : knownRoot;
  if (status.root.empty()) return status;
  status.metadata = knownMetadata.empty() ? gitPath(workspace, "--absolute-git-dir") : knownMetadata;
  // Porcelain v1 byte paths are relative to the repository root, even if a
  // workspace opened in a subdirectory restricts the requested paths.
  const auto output = git(workspace, {"status", "--porcelain=v1", "-z", "--untracked-files=all", "--", "."});
  if (!output) return {};
  for (size_t first = 0; first < output->size();) {
    const auto end = output->find('\0', first);
    if (end == output->npos || end - first < 4 || (*output)[first + 2] != ' ') break;
    const auto code = output->substr(first, 2);
    auto name = output->substr(first + 3, end - first - 3);
    if (name.ends_with('/')) name.pop_back();
    status.files.emplace(status.root / fromU8(name), code);
    first = end + 1;
    if (code.find_first_of("RC") != code.npos) {
      const auto original = output->find('\0', first);
      if (original == output->npos) break;
      if (code.find('R') != code.npos)
        status.files.emplace(status.root / fromU8(output->substr(first, original - first)), " D");
      first = original + 1;
    }
  }
  return status;
}

}
