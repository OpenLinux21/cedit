#include "clangd_session.hpp"

#include "child_process.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>
#include <thread>
#include <utility>

namespace {
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
constexpr size_t maxMessageSize = 16 * 1024 * 1024;
constexpr int initializationId = 1, shutdownId = 2;

std::string fileUri(const fs::path &path) {
  const auto bytes = path.generic_u8string();
  const std::string name(bytes.begin(), bytes.end());
  std::string uri = name.rfind("//", 0) == 0 ? "file:" :
                    !name.empty() && name.front() == '/' ? "file://" : "file:///";
  constexpr char hex[] = "0123456789ABCDEF";
  for (unsigned char c : name) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~') {
      uri += static_cast<char>(c);
    } else {
      uri += '%';
      uri += hex[c >> 4];
      uri += hex[c & 15];
    }
  }
  return uri;
}

int byteColumn(std::string_view text, size_t start, size_t units, bool utf8) {
  size_t end = text.find('\n', start);
  if (end == text.npos) end = text.size();
  if (end > start && text[end - 1] == '\r') --end;
  if (utf8) return static_cast<int>(std::min(units, end - start)) + 1;
  size_t pos = start;
  while (pos < end && units > 0) {
    unsigned char byte = text[pos];
    size_t width = byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
    size_t consumed = width == 4 ? 2 : 1;
    if (units < consumed || width > end - pos) break;
    pos += width;
    units -= consumed;
  }
  return static_cast<int>(pos - start) + 1;
}

AnalysisResult resultFor(const SourceSnapshot &source, AnalysisStatus status) {
  return {source.id, source.revision, {}, {}, status, false};
}
}

struct ClangdSession::State {
  struct Document {
    SourceSnapshot source;
    std::string uri;
    std::optional<CompileCommand> command;
    bool commandChanged = false;
    int version = 0;
  };
  fs::path root, compilationDirectory;
  std::unique_ptr<ChildProcess> child;
  std::map<int, Document> documents;
  std::vector<AnalysisResult> results;
  std::string input;
  int version = 0;
  bool initialized = false, failed = false, utf8 = false, shutdown = false;
  Clock::time_point deadline;

  bool send(const Json &message) {
    auto content = message.dump(-1, ' ', false, Json::error_handler_t::replace);
    return child->send("Content-Length: " + std::to_string(content.size()) + "\r\n\r\n" + content);
  }

  bool notify(const char *method, const Json &params) {
    return send({{"jsonrpc", "2.0"}, {"method", method}, {"params", params}});
  }

  void fail() {
    failed = true;
    child.reset();
    for (const auto &[id, document] : documents)
      results.push_back(resultFor(document.source, AnalysisStatus::ServerUnavailable));
    documents.clear();
  }

  void launch() {
    std::vector<std::string> args{"clangd", "--background-index=false", "-j=1",
                                  "--clang-tidy=false", "--log=error"};
    if (!compilationDirectory.empty())
      args.push_back("--compile-commands-dir=" + u8(compilationDirectory));
    child = std::make_unique<ChildProcess>();
    deadline = Clock::now() + std::chrono::seconds(5);
    const auto uri = fileUri(root);
    const Json capabilities = {
      {"general", {{"positionEncodings", {"utf-8", "utf-16"}}}},
      {"offsetEncoding", {"utf-8", "utf-16"}},
      {"textDocument", {{"publishDiagnostics", {{"versionSupport", true}}}}}
    };
    if (!child->start(args, root) ||
        !send({{"jsonrpc", "2.0"}, {"id", initializationId}, {"method", "initialize"},
               {"params", {{"processId", nullptr}, {"rootUri", uri}, {"capabilities", capabilities}}}}))
      fail();
  }

  bool publish(Document &doc) {
    if (doc.commandChanged && doc.command) {
      const Json command = {{"workingDirectory", u8(doc.command->directory)},
                            {"compilationCommand", doc.command->arguments}};
      if (!notify("workspace/didChangeConfiguration",
                  {{"settings", {{"compilationDatabaseChanges", {{u8(doc.source.path), command}}}}}}))
        return false;
      doc.commandChanged = false;
    }
    const int nextVersion = ++version;
    Json identity = {{"uri", doc.uri}, {"version", nextVersion}};
    bool sent;
    if (!doc.version) {
      identity["text"] = doc.source.text;
      identity["languageId"] = doc.source.language == SourceLanguage::Cpp ? "cpp" : "c";
      sent = notify("textDocument/didOpen", {{"textDocument", std::move(identity)}});
    } else {
      sent = notify("textDocument/didChange",
                    {{"textDocument", std::move(identity)}, {"wantDiagnostics", true},
                     {"contentChanges", Json::array({{{"text", doc.source.text}}})}});
    }
    if (sent) doc.version = nextVersion;
    return sent;
  }

  void diagnostics(const Json &params) {
    const auto uri = params.at("uri").get<std::string>();
    const int revision = params.value("version", -1);
    const auto it = std::find_if(documents.begin(), documents.end(), [&](const auto &entry) {
      return entry.second.uri == uri && entry.second.version == revision;
    });
    if (it == documents.end()) return;
    const auto &source = it->second.source;
    auto result = resultFor(source, AnalysisStatus::Ready);
    std::vector<size_t> lines{0};
    for (size_t i = 0; i < source.text.size(); ++i)
      if (source.text[i] == '\n') lines.push_back(i + 1);
    for (const auto &item : params.at("diagnostics")) {
      const auto &range = item.at("range");
      const auto &start = range.at("start");
      const auto line = start.at("line").get<size_t>();
      const auto column = start.at("character").get<size_t>();
      if (line >= lines.size()) continue;
      const int severity = item.value("severity", 1);
      const auto level = severity == 1 ? Level::Error : severity == 2 ? Level::Warning : Level::Note;
      const int first = static_cast<int>(lines[line]) + byteColumn(source.text, lines[line], column, utf8) - 1;
      const int col = 1 + static_cast<int>(std::count_if(source.text.begin() + lines[line],
                                                        source.text.begin() + first, [](unsigned char ch) {
        return (ch & 0xc0) != 0x80; // Count code points, excluding UTF-8 continuation bytes.
      }));
      const auto &end = range.at("end");
      const auto lastLine = end.at("line").get<size_t>();
      const int last = lastLine < lines.size()
          ? static_cast<int>(lines[lastLine]) + byteColumn(source.text, lines[lastLine],
                end.at("character").get<size_t>(), utf8) - 1
          : static_cast<int>(source.text.size());
      result.diagnostics.push_back({level, static_cast<int>(line) + 1, col, {},
                                    item.at("message").get<std::string>(), first, std::max(first, last)});
    }
    results.push_back(std::move(result));
  }

  bool handle(const Json &message) {
    if (!message.is_object()) return false;
    if (message.contains("method")) {
      if (message.at("method") == "textDocument/publishDiagnostics") {
        diagnostics(message.at("params"));
      } else if (message.contains("id")) {
        return send({{"jsonrpc", "2.0"}, {"id", message.at("id")},
                     {"error", {{"code", -32601}, {"message", "Method not supported"}}}});
      }
    } else if (message.contains("id") && message.at("id") == initializationId) {
      if (!message.contains("result")) return false;
      const auto &result = message.at("result");
      const auto &capabilities = result.at("capabilities");
      utf8 = capabilities.value("positionEncoding", result.value("offsetEncoding", "utf-16")) == "utf-8";
      initialized = true;
      if (!notify("initialized", Json::object())) return false;
      for (auto &[id, document] : documents)
        if (!publish(document)) return false;
    } else if (message.contains("id") && message.at("id") == shutdownId) {
      shutdown = true;
    }
    return true;
  }

  bool receive() {
    input += child->poll();
    while (!input.empty()) {
      const auto separator = input.find("\r\n\r\n");
      if (separator == input.npos) return input.size() <= 4096;
      constexpr std::string_view header = "Content-Length:";
      const auto key = input.find(header);
      if (key == input.npos || key >= separator) return false;
      auto begin = input.data() + key + header.size();
      const auto end = input.data() + input.find("\r\n", key);
      while (begin != end && *begin == ' ') ++begin;
      size_t length = 0;
      const auto parsed = std::from_chars(begin, end, length);
      if (parsed.ec != std::errc{} || parsed.ptr != end || length > maxMessageSize) return false;
      const auto start = separator + 4;
      if (length > input.size() - start) break;
      auto message = Json::parse(input.begin() + start, input.begin() + start + length, nullptr, false);
      input.erase(0, start + length);
      try {
        if (!handle(message)) return false;
      } catch (const Json::exception &) {
        return false;
      }
    }
    return true;
  }
};

ClangdSession::ClangdSession(fs::path root, fs::path compilationDirectory)
    : state(std::make_unique<State>()) {
  state->root = std::move(root);
  state->compilationDirectory = std::move(compilationDirectory);
}

ClangdSession::~ClangdSession() {
  auto &s = *state;
  if (!s.child || !s.initialized || !s.child->running()) return;
  if (!s.send({{"jsonrpc", "2.0"}, {"method", "shutdown"}, {"id", shutdownId}})) return;
  const auto deadline = Clock::now() + std::chrono::milliseconds(200);
  while (Clock::now() < deadline && s.child->running() && s.receive()) {
    if (s.shutdown) {
      if (!s.notify("exit", nullptr)) break;
      s.shutdown = false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

void ClangdSession::update(SourceSnapshot source, std::optional<CompileCommand> command) {
  auto &s = *state;
  // Keep the remaining JSON and transport cost bounded independently of the editor file limit.
  if (source.text.size() > 2 * 1024 * 1024) {
    close(source.id);
    s.results.push_back(resultFor(source, AnalysisStatus::TooLarge));
    return;
  }
  if (!s.child && !s.failed) s.launch();
  if (s.failed) {
    s.results.push_back(resultFor(source, AnalysisStatus::ServerUnavailable));
    return;
  }
  const auto path = source.path.empty() ? s.root / (".cedit-untitled-" + std::to_string(source.id) +
                       (source.language == SourceLanguage::Cpp ? ".cpp" : ".c")) : source.path;
  auto uri = fileUri(path);
  auto it = s.documents.find(source.id);
  if (it != s.documents.end() && it->second.uri != uri) close(source.id);
  if (s.failed) {
    s.results.push_back(resultFor(source, AnalysisStatus::ServerUnavailable));
    return;
  }
  auto &document = s.documents[source.id];
  if (!document.command || !command || !(*document.command == *command)) {
    document.command = std::move(command);
    document.commandChanged = document.command.has_value();
  }
  document.source = std::move(source);
  document.uri = std::move(uri);
  if (s.initialized && !s.publish(document)) s.fail();
}

void ClangdSession::close(int id) {
  auto &s = *state;
  auto it = s.documents.find(id);
  if (it == s.documents.end()) return;
  if (it->second.version && !s.notify("textDocument/didClose", {{"textDocument", {{"uri", it->second.uri}}}})) {
    s.fail();
    return;
  }
  s.documents.erase(it);
}

std::vector<AnalysisResult> ClangdSession::poll() {
  auto &s = *state;
  if (s.child && (!s.receive() || !s.child->running() || (!s.initialized && Clock::now() > s.deadline)))
    s.fail();
  return std::exchange(s.results, {});
}

bool ClangdSession::needsPolling() const { return state->child != nullptr; }
