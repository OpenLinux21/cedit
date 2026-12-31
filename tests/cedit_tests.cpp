#include "commands.hpp"
#include "child_process.hpp"
#include "debugger.hpp"
#include "document.hpp"
#include "fonts.hpp"
#include "i18n.hpp"
#include "language.hpp"
#include "settings.hpp"
#include "workspace_files.hpp"
#include "workspace_search.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;

void require(bool condition, const char *description) {
  if (!condition) throw std::runtime_error(description);
}

void environment(const char *key, const fs::path &value) {
#ifdef _WIN32
  const auto name = fs::path(key).wstring();
  _wputenv_s(name.c_str(), value.c_str());
#else
  setenv(key, value.c_str(), 1);
#endif
}

struct TestDirectory {
  fs::path root;
  TestDirectory() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    root = fs::temp_directory_path() / ("cedit-test-" + std::to_string(now));
    require(fs::create_directory(root), "create isolated test directory");
  }
  ~TestDirectory() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
};

void write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream file(path, std::ios::binary);
  file << text;
  file.close();
  require(static_cast<bool>(file), "write fixture");
}

void workspaceTest(const fs::path &root) {
  using namespace workspace_files;
  require(validName("单元.cpp") && !validName("../unit.cpp") && !validName(".") &&
          !validName("a\\b") && !validName(""), "validate a single file name");
#ifdef _WIN32
  require(!validName("COM1.txt") && !validName("name.") && !validName("NUL"),
          "reject Windows device names and trailing dots");
#endif
  const auto workspace = root / "workspace", source = workspace / fromU8("源码");
  const auto file = source / fromU8("单元.cpp"), renamed = source / fromU8("单元.CPP");
  require(!perform(Action::Directory, {}, workspace).error && !perform(Action::Directory, {}, source).error,
          "create workspace directories");
  require(!perform(Action::File, {}, file).error && fs::file_size(file) == 0, "create a UTF-8 file");
  write(file, "preserve");
  require(perform(Action::File, {}, file).error == std::errc::file_exists && fs::file_size(file) == 8,
          "new file never truncates an existing file");
  require(!perform(Action::Move, file, renamed).error && fs::file_size(renamed) == 8,
          "case-only rename of a UTF-8 file");
  const auto occupied = source / "occupied";
  write(occupied, "existing");
  require(perform(Action::Move, renamed, occupied).error == std::errc::file_exists &&
          fs::exists(renamed) && fs::file_size(occupied) == 8, "move never replaces a collision");
  require(perform(Action::Copy, source, source / "recursive").error == std::errc::invalid_argument,
          "directory cannot be copied into itself");

  Monitor monitor;
  monitor.refresh(workspace);
  const auto observed = [&](const fs::path &path, const fs::path &entry, bool exists) {
    const auto until = std::chrono::steady_clock::now() + 4s;
    do {
      auto changed = monitor.take();
      const auto listing = changed.find(path);
      if (listing != changed.end() && !listing->second.error) {
        const auto &entries = listing->second.entries;
        const bool present = std::any_of(entries.begin(), entries.end(), [&](const Entry &item) {
          return item.path == entry;
        });
        if (present == exists) return true;
      }
      std::this_thread::sleep_for(15ms);
    } while (std::chrono::steady_clock::now() < until);
    return false;
  };
  require(observed(workspace, source, true), "load initial listing");
  const auto copy = workspace / "copy", moved = workspace / "moved";
  require(!perform(Action::Copy, source, copy).error && fs::file_size(copy / renamed.filename()) == 8,
          "copy a populated directory");
  require(observed(workspace, copy, true), "watch reports a directory added without a manual refresh");
  require(!perform(Action::Move, copy, moved).error && fs::exists(moved / renamed.filename()),
          "move a populated directory");
  require(observed(workspace, moved, true), "watch reports a renamed directory");
  monitor.refresh(moved);
  require(observed(moved, moved / renamed.filename(), true), "watch loaded subtree");
  const auto external = moved / "external.c";
  write(external, "int external;");
  require(observed(moved, external, true), "observe external file creation");
  fs::remove(external);
  require(observed(moved, external, false), "observe external file removal");
  const auto outside = root / "outside";
  write(outside / "keep", "preserve");
  std::error_code linkError;
  fs::create_directory_symlink(outside, moved / "link", linkError);
  require(!perform(Action::Delete, moved).error && fs::exists(outside / "keep") && !fs::exists(moved),
          "recursive delete does not follow directory links");

  const std::atomic<bool> cancel{false};
  write(workspace / "build" / "generated.c", "generated");
  auto index = indexFiles(workspace, cancel);
  require(!index.incomplete && std::find(index.paths.begin(), index.paths.end(), renamed) != index.paths.end() &&
          std::find(index.paths.begin(), index.paths.end(), workspace / "build" / "generated.c") == index.paths.end(),
          "filesystem index skips generated directories outside Git");
  ChildProcess git;
  if (git.start({"git", "init", "--quiet"}, workspace)) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    do {
      git.poll();
      if (!git.finished()) std::this_thread::sleep_for(10ms);
    } while (!git.finished() && std::chrono::steady_clock::now() < deadline);
    const auto result = git.exit();
    if (result && result->code == 0 && !result->signal) {
      write(workspace / ".gitignore", "build/\n*.ignored\n");
      write(source / "skip.ignored", "ignored");
      index = indexFiles(source, cancel);
      require(index.paths == std::vector<fs::path>{occupied, renamed},
              "Git index respects .gitignore and lists paths relative to a nested workspace");
    }
  }
  write(renamed, "\xef\xbb\xbf" "first\r\n中文 target target\r\n");
  write(occupied, "target excluded");
  const auto matches = searchFiles(workspace, {{renamed, occupied}, false}, "target", "CPP", cancel);
  require(!matches.incomplete && matches.matches.size() == 2 &&
          matches.matches[0].file == renamed && matches.matches[0].line == 2 &&
          matches.matches[0].column == 8 && matches.matches[1].column == 15 &&
          matches.matches[0].preview == "中文 target target",
          "workspace search filters paths and keeps UTF-8 byte columns after BOM and CRLF normalization");
  write(occupied, "banana");
  const auto overlapping = searchFiles(workspace, {{occupied}, false}, "ana", {}, cancel);
  require(overlapping.matches.size() == 2 && overlapping.matches[0].column == 2 && overlapping.matches[1].column == 4,
          "workspace search includes overlapping exact matches");
  fs::resize_file(occupied, MAX_FILE_SIZE + 1);
  require(searchFiles(workspace, {{occupied}, false}, "ana", {}, cancel).incomplete,
          "oversized files produce an incomplete search notice");
  std::string repeated;
  for (int i = 0; i < 501; ++i) repeated += "target\n";
  write(renamed, repeated);
  const auto limited = searchFiles(workspace, {{renamed}, false}, "target", {}, cancel);
  require(limited.incomplete && limited.matches.size() == 500, "workspace search reports truncated matches");
  const std::atomic<bool> cancelled{true};
  require(searchFiles(workspace, {{renamed}, false}, "target", {}, cancelled).matches.empty(),
          "cancelled workspace searches do not visit files");
}

void settingsTest(const fs::path &root) {
  const auto config = root / "config", state = root / "state";
  environment("XDG_CONFIG_HOME", config);
  environment("XDG_STATE_HOME", state);
  auto settings = Settings::load();
  require(settings.locale == "en_US" && settings.fontSize == 14, "configuration defaults");
  require(colorValue(settings.interfaceOverrides, interfaceColors[EditorBg]) ==
          interfaceColors[EditorBg].rgb, "default editor color without overrides");
  settings.locale = "unavailable";
  settings.font = "JetBrains Mono"; // a legacy single-family preference
  settings.uiFont = "'Noto Sans', sans-serif";
  settings.fontSize = 21;
  settings.wrap = false;
  settings.panelCollapsed = true;
  settings.workspace = root;
  settings.recentFiles = {root / "file.cpp"};
  const auto activeFile = root / fromU8("活动.cpp");
  settings.sessionTabs = {{root / "file.cpp", 2, 8}, {activeFile, 17, 4}};
  settings.activeSessionFile = activeFile;
  settings.shortcuts = {{"file.quickOpen", "Ctrl+K"}, {"file.open", "Ctrl+S"}};
  settings.terminal.font = "DejaVu Sans Mono";
  settings.terminal.theme = terminal::TerminalSettings::Dark;
  settings.terminal.foreground = 0;
  settings.terminal.palette[5] = 0xDCE7EC;
  settings.terminal.arguments = {"-l"};
  settings.terminal.environment = {{"TEST_TERMINAL", "1"}};
  settings.interfaceOverrides["editor"] = 0xDCE7EC;
  settings.syntaxOverrides["function"] = 0x000000;
  auto &profiles = settings.projects[u8(root)];
  profiles.configuration = "Release";
  profiles.builds["Release"].target = "app";
  profiles.runProfile = "second";
  profiles.runs["first"].arguments = {"with spaces", ""};
  profiles.runs["second"].target = "app";
  profiles.runs["second"].environment = {{"RUN_MODE", "two"}};
  std::string error;
  require(settings.save(error), "save configuration and state");
  require(fs::exists(config / "cedit" / "settings.json"), "XDG config location");
  require(fs::exists(state / "cedit" / "session.json"), "XDG state location");
  settings = Settings::load();
  require(settings.fontSize == 21 && !settings.wrap && settings.panelCollapsed &&
          settings.workspace == root && settings.recentFiles.size() == 1, "configuration round trip");
  require(settings.activeSessionFile == activeFile && settings.sessionTabs.size() == 2 &&
          settings.sessionTabs[0].file == root / "file.cpp" && settings.sessionTabs[0].byteColumn == 8 &&
          settings.sessionTabs[1].file == activeFile && settings.sessionTabs[1].line == 17,
          "session preserves tab order, cursor positions and active file");
  require(settings.font == "JetBrains Mono" && settings.uiFont == "'Noto Sans', sans-serif",
          "legacy code font and UI font list round trip");
  require(settings.terminal.font == "DejaVu Sans Mono" &&
          settings.terminal.theme == terminal::TerminalSettings::Dark &&
          settings.terminal.foreground == 0 && settings.terminal.palette[5] == 0xDCE7EC &&
          settings.terminal.arguments == std::vector<std::string>{"-l"} &&
          settings.terminal.environment.at("TEST_TERMINAL") == "1", "terminal preferences round trip");
  require(settings.interfaceOverrides.at("editor") == 0xDCE7EC &&
          settings.syntaxOverrides.at("function") == 0, "palette override round trip, including black");
  const auto &saved = settings.projects.at(u8(root));
  require(saved.configuration == "Release" && saved.builds.at("Release").target == "app" &&
          saved.runProfile == "second" && saved.runs.at("first").arguments.back().empty() &&
          saved.runs.at("second").environment.at("RUN_MODE") == "two", "independent project profiles round trip");
  require(std::string(setUiLocale(settings.locale)) == "en_US", "locale fallback");
  require(std::string(setUiLocale("zh_CN")) == "zh_CN" && std::string(tr("Settings")) == "设置" &&
          std::string(uiLocales().at(1).label) == "Chinese (Simplified)", "Chinese UI with English language name");
  require(message("Ln {0}, Col {1}", {"1", "2"}) == "行 1，列 2", "translated message arguments");
  for (const auto &spec : commandSpecs())
    if (spec.command == CMD_PREFERENCES)
      require(commandLabel(spec) == "设置…", "localized command labels omit menu mnemonics");
  setUiLocale("en_US");
  require(message("{1} {0}", {"first", "second"}) == "second first", "message arguments");
  const auto fontList = parseFontList(R"(  'JetBrains Mono', "Name, With Comma", 'Family\'s Name', monospace  )");
  require(fontList && *fontList == std::vector<std::string>{"JetBrains Mono", "Name, With Comma",
                                                           "Family's Name", "monospace"},
          "VS Code style font list accepts quotes, escaped quotes, and embedded commas");
  require(parseFontList("  ")->empty() && !parseFontList("'Unclosed") &&
          !parseFontList("'Font' Extra") && !parseFontList("Font, ") && !parseFontList("Font,,monospace"),
          "empty font override and invalid font lists");
  CommandBindings bindings;
  bindings.load({});
  require(bindings.issues().empty() && bindings.shortcut(CMD_FILE_SYMBOLS) &&
          bindings.shortcut(CMD_TOGGLE_FOLD), "default editor commands have distinct shortcuts");
  bindings.load(settings.shortcuts);
  require(bindings.shortcut(CMD_QUICK_OPEN) == (FL_CTRL | 'k'), "custom binding");
  require(bindings.shortcut(CMD_PREFERENCES) == (FL_CTRL | ','), "settings have a keyboard entry point");
  require(bindings.shortcut(CMD_OPEN) == (FL_CTRL | 'o') && !bindings.issues().empty(), "key conflict");
  require(!bindings.rebind(CMD_OPEN, "c", error), "plain letters remain available for editing");
  bindings.load({{"file.save", "Ctrl+K"}, {"file.open", "Ctrl+S"}});
  require(bindings.shortcut(CMD_OPEN) == (FL_CTRL | 's') &&
          bindings.shortcut(CMD_SAVE) == (FL_CTRL | 'k') && bindings.issues().empty(),
          "reuse a key freed by an override regardless of command order");

  write(config / "cedit" / "settings.json",
        R"({"interfaceColors":{"editor":"#a1B2c3","status":"#12Z456","tree":3},"fontSize":18})");
  const auto partial = Settings::load();
  require(partial.fontSize == 18 && partial.interfaceOverrides.size() == 1 &&
          partial.interfaceOverrides.at("editor") == 0xA1B2C3 &&
          colorValue(partial.interfaceOverrides, interfaceColors[StatusBg]) == interfaceColors[StatusBg].rgb,
          "invalid or absent colors fall back individually");
  write(config / "cedit" / "settings.json", "{bad");
  require(Settings::load().fontSize == 14 && Settings::load().panelCollapsed, "corrupt configuration fallback");
  const auto session = state / "cedit" / "session.json";
  write(session, nlohmann::json{{"activeFile", "relative.c"},
         {"tabs", nlohmann::json::array({nullptr, {{"file", "relative.c"}},
                                        {{"file", u8(activeFile)}, {"line", -10}, {"byteColumn", "bad"}}})}}.dump());
  const auto sanitized = Settings::load();
  require(sanitized.activeSessionFile.empty() && sanitized.sessionTabs.size() == 1 &&
          sanitized.sessionTabs.front().line == 1 && sanitized.sessionTabs.front().byteColumn == 1,
          "malformed session entries are ignored or clamped");
  write(session, nlohmann::json{{"recentFiles", nlohmann::json::array({u8(activeFile)})}}.dump());
  const auto legacy = Settings::load();
  require(legacy.sessionTabs.empty() && legacy.activeSessionFile.empty() && legacy.recentFiles.size() == 1,
          "previous session format remains readable");
#ifndef _WIN32
  environment("HOME", root);
  environment("XDG_CONFIG_HOME", "relative");
  environment("XDG_STATE_HOME", "");
  require(settings.save(error), "fallback directories");
  require(fs::exists(root / ".config/cedit/settings.json") &&
          fs::exists(root / ".local/state/cedit/session.json"), "XDG empty/relative variables ignored");
#endif

  const auto source = root / "legacy.c";
  write(source, "\xef\xbb\xbf" "int x;\r\n");
  FileData data;
  require(readFile(source, data, error) && data.bom && data.crlf && data.text == "int x;\n", "UTF-8 BOM and CRLF");
  const auto stamp = fs::last_write_time(source);
  fs::last_write_time(source, stamp - 10s);
  require(!writeFile(source, "obsolete", error, stamp), "save refuses a changed file after overwrite confirmation");
  const auto confirmed = fs::last_write_time(source);
  fs::remove(source);
  require(!writeFile(source, "obsolete", error, confirmed) && !fs::exists(source),
          "save refuses to recreate a file removed after overwrite confirmation");
  write(source, "\xef\xbb\xbf" "int x;\r\n");

  const auto link = root / "linked.c";
  std::error_code linkError;
  fs::create_symlink(source.filename(), link, linkError);
  if (!linkError) {
    require(writeFile(link, "\xef\xbb\xbf" "int y;\r\n", error) && fs::is_symlink(link),
            "saving through a symlink preserves the link");
    FileData updated;
    require(readFile(source, updated, error) && updated.bom && updated.crlf && updated.text == "int y;\n",
            "saving through a symlink writes its target");
    fs::remove(source);
    require(!writeFile(link, "int z;\n", error) && fs::is_symlink(link) && !fs::exists(source),
            "saving through a dangling symlink fails without replacing it");
  }

  std::vector<project::Location> points{{source, 2, 1}, {source, 4, 1}, {link, 4, 1}};
  debug::moveBreakpointsForEdit(points, source, 2, 0, 2, true);
  require(points[0].line == 4 && points[1].line == 6 && points[2].line == 4,
          "line start insertions move the affected and subsequent breakpoints in one file");
  debug::moveBreakpointsForEdit(points, source, 4, 0, 1, false);
  require(points[0].line == 4 && points[1].line == 7, "splitting a line keeps its existing breakpoint");
  debug::moveBreakpointsForEdit(points, source, 4, 3, 0, true);
  require(points.size() == 2 && points[0].line == 4 && points[1].file == link,
          "deleting multiple lines merges breakpoints that land on the same line");
}

struct AnalysisFixture {
  std::mutex mutex;
  std::condition_variable signal;
  unsigned signals = 0;
  LanguageAnalysis analysis{[this] {
    {
      std::lock_guard lock(mutex);
      ++signals;
    }
    signal.notify_one();
  }};

  std::vector<AnalysisResult> wait(int id, unsigned long revision) {
    std::vector<AnalysisResult> collected;
    bool styles = false, diagnostics = false;
    auto deadline = std::chrono::steady_clock::now() + 8s;
    while (!styles || !diagnostics) {
      {
        std::unique_lock lock(mutex);
        if (!signal.wait_until(lock, deadline, [this] { return signals > 0; }))
          throw std::runtime_error("analysis timed out for document " + std::to_string(id) +
                                   " revision " + std::to_string(revision));
        signals = 0;
      }
      for (auto &item : analysis.take()) {
        if (item.id != id || item.revision != revision) continue;
        styles |= item.hasStyles;
        diagnostics |= item.status != AnalysisStatus::Pending;
        collected.push_back(std::move(item));
      }
    }
    return collected;
  }

  AnalysisResult waitDefinition(unsigned long request) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    for (;;) {
      {
        std::unique_lock lock(mutex);
        require(signal.wait_until(lock, deadline, [this] { return signals > 0; }), "definition lookup timed out");
        signals = 0;
      }
      for (auto &item : analysis.take())
        if (item.definition && item.definition->request == request) return std::move(item);
    }
  }
};

void languageTest(const fs::path &root, bool serverAvailable) {
  require(sourceLanguage("code.C") == SourceLanguage::Cpp && sourceLanguage("code.hpp") == SourceLanguage::Cpp &&
          sourceLanguage("code.c") == SourceLanguage::C && sourceLanguage("text.txt") == SourceLanguage::None,
          "C and C++ source classification");
  if (!serverAvailable) environment("PATH", root / "nonexistent");

  const auto file = root / fromU8("代码 test.cpp"), database = root / "build";
  write(file, "int main() { return 0; }\n");
  const auto header = root / "include" / fromU8("项目 space.hpp");
  write(header, "/* 中😀 */ constexpr int answer = 42;\n");
  const nlohmann::json command = {
    {"directory", u8(root)}, {"file", u8(file)},
    {"arguments", {"clang++", "-std=c++20", "-DCEDIT_TEST=1", "-I", u8(root / "include"), "-c", u8(file)}}
  };
  write(database / "compile_commands.json", nlohmann::json::array({command}).dump());

  AnalysisFixture fixture;
  fixture.analysis.workspace(root, database);
  const std::string text = "#include \"项目 space.hpp\"\n#ifndef CEDIT_TEST\n#error Wrong compilation database\n"
                             "#endif\nnamespace demo { int f() { /* 中😀 */ return missing + answer; } }\n"
                            "#define LOCAL_LIMIT 5\n"
                            "struct Widget { int field; };\n"
                            "enum Token { Constant };\n"
                            "int process(Widget widget) { return widget.field + Constant + LOCAL_LIMIT; }\n"
                            "int invoke() {\n  /* unmatched { in a comment */\n  return process(Widget{});\n}\n";
  fixture.analysis.analyze({1, 1, file, SourceLanguage::Cpp, text});
  for (const auto &result : fixture.wait(1, 1)) {
    if (result.hasStyles) {
      require(result.styles.size() == text.size(), "one style per byte, including UTF-8");
      const auto hasStyle = [&](std::string_view word, char style, size_t offset = 0) {
        const auto begin = text.find(word, offset);
        return begin != text.npos && result.styles.compare(begin, word.size(), std::string(word.size(), style)) == 0;
      };
      require(hasStyle("namespace", Keyword) && hasStyle("/* 中😀 */", Comment),
              "libclang C++ keyword and UTF-8 comment styles");
      require(hasStyle("demo", Namespace) && hasStyle("Widget", UserType) &&
              hasStyle("process", Function) && hasStyle("process", Function, text.find("int invoke")) &&
              hasStyle("field", Member, text.find("return widget")) &&
              hasStyle("Constant", EnumConstant, text.find("return widget")) &&
              hasStyle("LOCAL_LIMIT", Macro) && hasStyle("LOCAL_LIMIT", Macro, text.find("return widget")) &&
               hasStyle("+", Punctuation), "semantic roles in C++ declarations and function bodies");
      const auto body = text.find('{', text.find("int invoke"));
      const auto close = text.rfind('}');
      require(std::find(result.structure.brackets.begin(), result.structure.brackets.end(),
                        std::pair{static_cast<int>(body), static_cast<int>(close)}) !=
                  result.structure.brackets.end(), "bracket matching ignores braces in comments");
      require(std::any_of(result.structure.folds.begin(), result.structure.folds.end(), [&](const auto &fold) {
        return fold.header == static_cast<int>(text.find("int invoke")) &&
               fold.begin == static_cast<int>(body + 2) && fold.end == static_cast<int>(close);
      }), "fold spans hide complete interior lines");
      require(std::any_of(result.structure.symbols.begin(), result.structure.symbols.end(), [](const auto &symbol) {
        return symbol.name == "invoke" && symbol.line > 0 && symbol.column > 0;
      }), "libclang returns a source location for file symbol navigation");
      continue;
    }
    if (!serverAvailable) {
      require(result.status == AnalysisStatus::ServerUnavailable, "clangd absence reported");
      continue;
    }
    require(result.status == AnalysisStatus::Ready, "real clangd produced versioned diagnostics");
    const auto expected = std::string_view("namespace demo { int f() { /* xx */ return ").size() + 1;
    const auto errors = std::count_if(result.diagnostics.begin(), result.diagnostics.end(),
                                     [](const auto &diag) { return diag.level == Level::Error; });
    require(errors == 1, "clangd honored the compile database, macro and project include");
    require(std::any_of(result.diagnostics.begin(), result.diagnostics.end(), [&](const auto &diag) {
      return diag.line == 5 && diag.col == static_cast<int>(expected) &&
             diag.begin == static_cast<int>(text.find("missing")) && diag.end > diag.begin &&
             diag.message.find("missing") != std::string::npos;
    }), "diagnostic has a character column and a UTF-8 byte range");
  }
  if (!serverAvailable) {
    fixture.analysis.findDefinition({1, 1, file, SourceLanguage::Cpp, text},
                                    static_cast<int>(text.find("answer")), 1);
    require(fixture.waitDefinition(1).status == AnalysisStatus::ServerUnavailable,
            "definition lookup handles missing clangd");
    return;
  }
  auto corrected = text;
  corrected.replace(corrected.find("missing + "), 10, "");
  fixture.analysis.analyze({1, 2, file, SourceLanguage::Cpp, corrected});
  for (const auto &result : fixture.wait(1, 2))
    if (!result.hasStyles)
      require(result.status == AnalysisStatus::Ready && result.diagnostics.empty(), "fixed revision clears diagnostics");
  fixture.analysis.findDefinition({1, 2, file, SourceLanguage::Cpp, corrected},
                                  static_cast<int>(corrected.find("answer")), 2);
  const auto definition = fixture.waitDefinition(2);
  require(definition.id == 1 && definition.revision == 2 && definition.status == AnalysisStatus::Ready &&
          !definition.definition->locations.empty(), "definition lookup returns the matching snapshot and request");
  const auto &location = definition.definition->locations.front();
  require(samePath(location.file, header) && location.line == 0 &&
          static_cast<size_t>(location.character) == (location.utf8 ? std::string_view("/* 中😀 */ constexpr int ").size()
                                                                  : std::u16string_view(u"/* 中😀 */ constexpr int ").size()),
          "definition lookup decodes UTF-8 paths and preserves clangd position encoding");
  fixture.analysis.close(1);
  const std::string cText = "int f(void) { return undeclared_c_name; }\n";
  fixture.analysis.analyze({2, 1, {}, SourceLanguage::C, cText});
  for (const auto &result : fixture.wait(2, 1)) {
    if (result.hasStyles) {
      require(!result.styles.empty() && result.styles.front() == BuiltinType,
              "libclang highlights an untitled C file");
    } else {
      require(result.status == AnalysisStatus::Ready && !result.diagnostics.empty() &&
              result.diagnostics.front().message.find("undeclared_c_name") != std::string::npos,
              "clangd diagnoses an unsaved C file");
    }
  }
}

void databaseTest(const fs::path &root) {
  const auto source = root / "src" / "owner.cpp";
  const auto header = root / "headers" / "unrelated name.h";
  const auto directory = root / "build";
  const auto database = directory / "compile_commands.json";
  write(source, "#include \"unrelated name.h\"\nint main() { return 0; }\n");
  write(header, "#include <profile.hpp>\nint choice = PROFILE_VALUE;\n");
  write(root / "type one" / "profile.hpp", "#define PROFILE_VALUE 42\n");
  write(root / "type two" / "profile.hpp", "#define PROFILE_VALUE 24\n");
  const std::string args = "clang++ -std=c++20 -I ../headers -I ";
  const auto first = args + "\"../type one\" -c ../src/owner.cpp";
  const auto swapped = args + "\"../type two\" -DSECOND_PROFILE=1 -c ../src/owner.cpp";
  auto configure = [&](const std::string &command) {
    const nlohmann::json entry{{"directory", "."}, {"file", "../src/owner.cpp"}, {"command", command}};
    std::string error;
    require(writeFile(database, nlohmann::json::array({entry}).dump(), error), "atomically update database");
  };
  fs::create_directories(directory);
  configure(first);
  AnalysisFixture fixture;
  fixture.analysis.workspace(root, directory);
  const std::string sourceText = "#include \"unrelated name.h\"\nint main() { return choice; }\n";
  fixture.analysis.analyze({1, 1, source, SourceLanguage::Cpp, sourceText});
  for (const auto &result : fixture.wait(1, 1))
    if (!result.hasStyles) require(result.diagnostics.empty(), "relative command and include search path");
  const std::string headerText = "#include <profile.hpp>\n#ifndef SECOND_PROFILE\n"
                                 "#error profile is not second\n#endif\nint choice = PROFILE_VALUE;\n";
  const auto macro = headerText.find("PROFILE_VALUE");
  fixture.analysis.analyze({2, 1, header, SourceLanguage::C, headerText});
  for (const auto &result : fixture.wait(2, 1)) {
    if (result.hasStyles) require(result.styles.at(macro) == Macro, "libclang uses including TU for a .h file");
    else require(result.diagnostics.size() == 1 && result.diagnostics[0].line == 3,
                 "clangd uses the same header command");
  }
  configure(swapped);
  for (const auto &result : fixture.wait(2, 1)) {
    if (result.hasStyles) require(result.styles.at(macro) == Macro, "updated libclang command preserves project macros");
    else require(result.diagnostics.empty(), "clangd refreshes an open header after an external database change");
  }
}

void toolchainTest(const fs::path &root, const fs::path &compiler, const std::string &shell) {
  // A compiler wrapper, the way Nix builds them: a script that executes the
  // real compiler with flags a compilation database never shows. In-process
  // parsing only sees the database, so the probe must recover the injected
  // system include paths and macros by asking the wrapper itself.
  AnalysisFixture fixture;

  const auto workspace = root / "wrapped";
  const auto wrapper = workspace / "bin" / "clang++";
  const auto include = workspace / "sdk";
  const auto source = workspace / "app.cpp";
  write(include / "wrapped.h", "#define WRAP_SDK 7\n");
  const auto shebang = "#!" + shell + "\n";
  const auto writeWrapper = [&](const std::string &layer) {
    write(wrapper, shebang + "exec '" + u8(compiler) + "' -isystem '" + u8(include) +
                       "' -DWRAPPER_LAYER=" + layer + " \"$@\"\n");
    std::error_code error;
    fs::permissions(wrapper, fs::perms::owner_all | fs::perms::group_exec | fs::perms::others_exec,
                    error);
    require(!error, "make the fake compiler wrapper executable");
  };
  writeWrapper("1");
  const auto text = [](const std::string &layer) {
    return "#include <stddef.h>\n#include <vector>\n#include <wrapped.h>\n#if WRAPPER_LAYER != " + layer +
           "\n#error wrong wrapper layer\n#endif\nstatic_assert(WRAP_SDK == 7, \"wrapped\");\n"
           "std::vector<int> values;\n";
  };
  const nlohmann::json command = {
      {"directory", u8(workspace)}, {"file", u8(source)},
      {"arguments", {u8(wrapper), "-std=c++17", "-c", u8(source)}}};
  write(workspace / "build" / "compile_commands.json", nlohmann::json::array({command}).dump());

  fixture.analysis.workspace(workspace, workspace / "build");
  fixture.analysis.analyze({1, 1, source, SourceLanguage::Cpp, text("1")});
  for (const auto &result : fixture.wait(1, 1)) {
    if (result.hasStyles) {
      const auto hasStyle = [&](std::string_view word, char style) {
        const auto begin = text("1").find(word);
        return begin != text("1").npos &&
               result.styles.compare(begin, word.size(), std::string(word.size(), style)) == 0;
      };
      require(hasStyle("WRAP_SDK", Macro), "libclang resolves headers a wrapper injects");
      continue;
    }
    require(result.status == AnalysisStatus::Ready, "clangd analyzed through the wrapper");
    const auto errors = std::count_if(result.diagnostics.begin(), result.diagnostics.end(),
                                      [](const auto &diag) { return diag.level == Level::Error; });
    require(errors == 0, "wrapper system headers and macros reach clangd without cascade errors");
  }

  // Replacing the wrapper with another layer must invalidate the probe cache
  // without touching the compilation database.
  writeWrapper("2");
  const auto stamp = fs::last_write_time(wrapper);
  fs::last_write_time(wrapper, stamp + std::chrono::seconds(2));
  fixture.analysis.analyze({1, 2, source, SourceLanguage::Cpp, text("2")});
  for (const auto &result : fixture.wait(1, 2)) {
    if (result.hasStyles) continue;
    const auto errors = std::count_if(result.diagnostics.begin(), result.diagnostics.end(),
                                      [](const auto &diag) { return diag.level == Level::Error; });
    require(errors == 0, "a changed wrapper refreshes the probed arguments");
  }

  // A bare compiler name resolves through PATH, so entering another shell
  // environment repoints the probe without any Nix-specific knowledge.
  const auto bare = root / "bare";
  write(bare / "sdk" / "only.h", "#define BARE_ONLY 3\n");
  write(bare / "bin" / "clang++",
        shebang + "exec '" + u8(compiler) + "' -isystem '" + u8(bare / "sdk") +
            "' -DBARE_LAYER=1 \"$@\"\n");
  std::error_code permissionError;
  fs::permissions(bare / "bin" / "clang++",
                  fs::perms::owner_all | fs::perms::group_exec | fs::perms::others_exec,
                  permissionError);
  require(!permissionError, "make the PATH compiler executable");
  const auto bareSource = bare / "main.cpp";
  const std::string bareText = "#include <only.h>\n#if BARE_LAYER != 1\n#error bare compiler unresolved\n"
                               "#endif\nstatic_assert(BARE_ONLY == 3, \"bare\");\n";
  const nlohmann::json bareCommand = {
      {"directory", u8(bare)}, {"file", u8(bareSource)},
      {"arguments", {"clang++", "-c", u8(bareSource)}}};
  write(bare / "build" / "compile_commands.json", nlohmann::json::array({bareCommand}).dump());
  const char *path = std::getenv("PATH");
  const std::string search = path ? path : "";
  // A ccache masquerade found by CMake must keep finding the real compiler
  // when this test prepends another clang++ to PATH.
  if (!search.empty() && !std::getenv("CCACHE_PATH")) environment("CCACHE_PATH", fs::path(search));
  environment("PATH", fs::path(u8(bare / "bin") + ":" + search));
  fixture.analysis.workspace(bare, bare / "build");
  fixture.analysis.analyze({2, 1, bareSource, SourceLanguage::Cpp, bareText});
  for (const auto &result : fixture.wait(2, 1)) {
    if (result.hasStyles) {
      const auto begin = bareText.find("BARE_ONLY");
      require(begin != bareText.npos &&
                  result.styles.compare(begin, 9, std::string(9, Macro)) == 0,
              "a bare compiler name probes through PATH");
      continue;
    }
    const auto errors = std::count_if(result.diagnostics.begin(), result.diagnostics.end(),
                                      [](const auto &diag) { return diag.level == Level::Error; });
    require(errors == 0, "clangd uses the PATH-resolved compiler flags");
  }

  // An unusable compiler degrades to the previous behavior instead of
  // blocking analysis.
  const auto broken = root / "broken";
  const auto brokenSource = broken / "main.cpp";
  const nlohmann::json brokenCommand = {
      {"directory", u8(broken)}, {"file", u8(brokenSource)},
      {"arguments", {u8(broken / "missing" / "cxx"), "-c", u8(brokenSource)}}};
  write(broken / "build" / "compile_commands.json", nlohmann::json::array({brokenCommand}).dump());
  fixture.analysis.workspace(broken, broken / "build");
  fixture.analysis.analyze({3, 1, brokenSource, SourceLanguage::Cpp,
                            "int fallback(void) { return 1; }\n"});
  for (const auto &result : fixture.wait(3, 1))
    if (result.hasStyles)
      require(!result.styles.empty(), "an unresolvable compiler keeps editing alive");

  const auto custom = root / "custom";
  const auto driver = custom / "bin" / "toolchain-cxx";
  const auto trace = custom / "probes";
  const auto first = custom / "first.cpp", second = custom / "second.cpp",
             same = custom / "same-context.cpp";
  const auto sdk = custom / "SDK #1", other = custom / "SDK #2";
  const auto forced = custom / "forced header.h";
  write(sdk / "first.h", "#define SDK_VALUE 11\n");
  write(other / "second.h", "#define SDK_VALUE 22\n#define AFTER_REFRESH 22\n");
  write(forced, "#ifndef CEDIT_FORCED_HEADER\n#define CEDIT_FORCED_HEADER\n"
                "constexpr int forced_value = 5;\n#endif\n");
  write(driver, shebang + "printf 'probe\\n' >> '" + u8(trace) + "'\n"
                "sdk=$CEDIT_TEST_SDK\nfor flag do\n"
                "  case \"$flag\" in --sysroot=*) sdk=${flag#--sysroot=} ;; esac\n"
                "done\nexec '" + u8(compiler) + "' -DWRAPPER_DEFAULT=1 -isystem \"$sdk\" "
                "-include '" + u8(forced) + "' \"$@\"\n");
  fs::permissions(driver, fs::perms::owner_all);
  const auto entry = [&](const fs::path &file, bool customSysroot) {
    std::vector<std::string> arguments{u8(driver), customSysroot ? "-std=c++20" : "-std=c++17",
                                       "-U", "WRAPPER_DEFAULT", "-c", u8(file)};
    if (customSysroot) arguments.push_back("--sysroot=" + u8(other));
    return nlohmann::json{{"directory", u8(custom)}, {"file", u8(file)}, {"arguments", arguments}};
  };
  write(custom / "compile_commands.json", nlohmann::json::array({
      entry(first, false), entry(second, true), entry(same, false)}).dump());
  const auto check = [&](int id, unsigned long revision, const fs::path &file,
                         const std::string &name, int value, bool cxx20) {
    const auto text = "#include <" + name + ">\n#ifdef WRAPPER_DEFAULT\n"
                      "#error explicit undefinition ignored\n#endif\n#if __cplusplus " +
                      (cxx20 ? "<" : ">=") + " 202002L\n#error wrong standard\n#endif\n"
                      "static_assert(SDK_VALUE == " + std::to_string(value) + " && forced_value == 5);\n";
    fixture.analysis.analyze({id, revision, file, SourceLanguage::Cpp, text});
    for (const auto &result : fixture.wait(id, revision)) {
      if (result.hasStyles) {
        require(result.styles.compare(text.find("SDK_VALUE"), 9, std::string(9, Macro)) == 0,
                "libclang sees the SDK header from the active wrapper environment");
      } else {
        require(result.status == AnalysisStatus::Ready &&
                    std::none_of(result.diagnostics.begin(), result.diagnostics.end(),
                                 [](const auto &diag) { return diag.level == Level::Error; }),
                "clangd preserves explicit macro and standard options with wrapper flags");
      }
    }
  };
  const auto probes = [&] {
    std::ifstream input(trace);
    return std::count(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>(), '\n');
  };
  environment("CEDIT_TEST_SDK", sdk);
  fixture.analysis.workspace(custom, {});
  check(4, 1, first, "first.h", 11, false);
  const std::string idleText =
      "#if __has_include(<second.h>)\n#include <second.h>\nstatic_assert(AFTER_REFRESH == 22);\n"
      "#else\n#include <first.h>\nstatic_assert(SDK_VALUE == 11);\n#endif\n";
  fixture.analysis.analyze({6, 1, same, SourceLanguage::Cpp, idleText});
  fixture.wait(6, 1);
  require(probes() == 1, "an unchanged toolchain context reuses its probe");
  check(5, 1, second, "second.h", 22, true);
  require(probes() == 2, "distinct sysroot and standard options select a separate probe");
  environment("CEDIT_TEST_SDK", other);
  for (const auto &result : fixture.wait(6, 1)) {
    if (result.hasStyles)
      require(result.styles.compare(idleText.find("AFTER_REFRESH"), 13, std::string(13, Macro)) == 0,
              "an open buffer refreshes on environment change without a new edit");
    else
      require(result.status == AnalysisStatus::Ready && result.diagnostics.empty(),
              "clangd refreshes open-buffer diagnostics on environment change");
  }
  check(4, 2, first, "second.h", 22, false);
}

std::vector<project::Event> waitForJob(project::Jobs &jobs, std::function<void(const project::Event &)> onEvent = {}) {
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  std::vector<project::Event> collected;
  while (std::chrono::steady_clock::now() < deadline) {
    for (auto &event : jobs.take()) {
      if (onEvent) onEvent(event);
      collected.push_back(std::move(event));
      if (collected.back().kind == project::Event::Kind::Finished) return collected;
    }
    std::this_thread::sleep_for(15ms);
  }
  throw std::runtime_error("project task did not finish");
}

void projectTest(const fs::path &root) {
  const auto cmake = root / "cmake project";
  write(cmake / "CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(example C)\n"
                                 "add_library(value STATIC value.c)\nadd_executable(app main.c)\n"
                                 "target_link_libraries(app PRIVATE value)\n"
                                 "target_compile_definitions(app PRIVATE ${PROFILE_FLAGS})\n");
  write(cmake / "value.c", "int value(void) { return 7; }\n");
  write(cmake / "main.c", "#include <stdio.h>\n#include <stdlib.h>\nint value(void);\n"
        "int main(int argc, char **argv) { printf(\"%d %s %s\\n\", value(), argv[argc-1], getenv(\"TEST_MODE\")); }\n");
  project::Jobs jobs;
  project::Request request;
  request.root = cmake;
  request.build.target = "app";
  request.run.arguments = {"one argument"};
  request.run.environment = {{"TEST_MODE", "custom"}};
  request.action = project::Action::BuildRun;
  jobs.submit(request);
  const auto events = waitForJob(jobs);
  if (!events.back().success)
    for (const auto &event : events) std::cerr << event.text << '\n';
  require(events.back().success && events.back().elapsed.count() > 0, "CMake configure, build and run");
  require(std::any_of(events.begin(), events.end(), [](const auto &event) { return event.text == "7 one argument custom"; }),
          "argv and environment reach executable");
  const auto metadata = std::find_if(events.rbegin(), events.rend(), [](const auto &event) { return !!event.model; });
  require(metadata != events.rend() && fs::is_regular_file(metadata->model->database), "CMake exports a database");
  const auto &targets = metadata->model->targets;
  const auto app = std::find_if(targets.begin(), targets.end(), [](const auto &target) { return target.name == "app"; });
  require(app != targets.end() && app->dependencies.size() == 1 && app->sources.size() == 1 &&
          fs::is_regular_file(app->artifacts.front()), "File API artifacts, sources and dependencies");
  request.action = project::Action::Build;
  jobs.submit(request);
  require(waitForJob(jobs).back().success, "second build reuses CMake build directory");
  request.build.variables["PROFILE_FLAGS"] = "CHANGED_PROFILE";
  jobs.submit(request);
  require(waitForJob(jobs).back().success, "updated CMake settings regenerate an existing build");
  std::ifstream updated(metadata->model->database);
  require(nlohmann::json::parse(updated).dump().find("CHANGED_PROFILE") != std::string::npos,
          "updated compile definition appears in the database");
  request.build.configuration = "Release";
  request.action = project::Action::Configure;
  jobs.submit(request);
  require(waitForJob(jobs).back().success && fs::is_regular_file(cmake / ".cedit/build/Release/CMakeCache.txt"),
          "Debug and Release use separate directories");
  fs::remove(cmake / ".cedit/build/Release/compile_commands.json");
  bool removedDatabase = false;
  const auto changed = std::chrono::steady_clock::now() + 4s;
  while (!removedDatabase && std::chrono::steady_clock::now() < changed) {
    for (const auto &event : jobs.take())
      if (event.model && event.model->database.empty()) removedDatabase = true;
    std::this_thread::sleep_for(20ms);
  }
  require(removedDatabase, "background model notices an externally removed compilation database");

  const auto make = root / "make project";
  write(make / "Makefile", "all: named\nnamed:\n\t@echo make-output\n"
                          "bad:\n\t@echo 'failed.c:12:8: error: failure' >&2; exit 3\n"
                          "slow:\n\t@echo started; sleep 1; touch survived\n");
  request = {};
  request.root = make;
  request.action = project::Action::Configure;
  jobs.submit(request);
  const auto enumerated = waitForJob(jobs);
  require(enumerated.back().success &&
          std::any_of(enumerated.begin(), enumerated.end(), [](const auto &event) {
            return event.model && event.model->system == project::System::Make &&
              std::any_of(event.model->targets.begin(), event.model->targets.end(), [](const auto &target) {
                return target.name == "named";
              });
          }), "GNU Make target database");
  request.action = project::Action::Build;
  request.build.target = "bad";
  jobs.submit(request);
  const auto failed = waitForJob(jobs);
  require(!failed.back().success && std::any_of(failed.begin(), failed.end(), [&](const auto &event) {
            return event.location.file == make / "failed.c" && event.location.line == 12 && event.location.column == 8;
          }), "stderr compiler errors have source locations; failed task reports nonzero exit");
  request.build.target = "slow";
  jobs.submit(request);
  require(waitForJob(jobs, [&](const auto &event) {
    if (event.text == "started") jobs.cancel();
  }).back().cancelled, "cancel after live output and before the process exits");
  std::this_thread::sleep_for(1100ms);
  require(!fs::exists(make / "survived"), "cancel terminates descendants");
  request.build.target = "named";
  jobs.submit(request);
  require(waitForJob(jobs).back().success, "can rebuild after cancellation");
}

void debugTest(const fs::path &root, const fs::path &gdb, const fs::path &compiler) {
  const auto source = root / "debug example.c";
  const auto program = root / "debug example";
  write(source, "#include <stdio.h>\n#include <stdlib.h>\n"
                "static int work(void) {\n  int count = 42;\n  return count;\n}\n"
                "int main(int argc, char **argv) {\n  char input[80];\n  int local = work();\n"
                "  if (!fgets(input, sizeof(input), stdin)) return 3;\n"
                "  printf(\"%d %s %s %s\", local, argv[argc-1], getenv(\"TEST_MODE\"), input);\n"
                "  return 0;\n}\n");
  ChildProcess build;
  require(build.start({u8(compiler), "-g", "-O0", u8(source), "-o", u8(program)}, root,
                      {true, true, {}}), "spawn C compiler for GDB test");
  const auto deadline = std::chrono::steady_clock::now() + 8s;
  while (!build.finished() && std::chrono::steady_clock::now() < deadline) {
    build.poll();
    std::this_thread::sleep_for(10ms);
  }
  require(build.finished() && build.exit()->code == 0, "build a debuggable native executable");

  debug::Debugger debugger;
  const project::Launch launch{gdb, program, root, {"arg with spaces;$"},
                               {{"TEST_MODE", "two words"}}};
  debugger.start(launch, {{source, 5, 1}});
  int stops = 0;
  bool breakpoint = false, removed = false, stack = false, locals = false, exited = false;
  std::string output;
  auto poll = [&](auto onEvent) {
    const auto until = std::chrono::steady_clock::now() + 12s;
    while (std::chrono::steady_clock::now() < until) {
      for (const auto &event : debugger.take()) {
        output += event.text;
        if (event.kind == debug::Event::Kind::State && event.status == debug::Status::Failed)
          throw std::runtime_error(output);
        onEvent(event);
      }
      if (exited) return;
      std::this_thread::sleep_for(10ms);
    }
    throw std::runtime_error("GDB test timed out: " + output);
  };
  poll([&](const debug::Event &event) {
    if (event.kind == debug::Event::Kind::Breakpoints) {
      if (event.breakpoints.size() == 1) breakpoint = static_cast<bool>(event.breakpoints.front().resolved);
      if (breakpoint && event.breakpoints.empty()) {
        removed = true;
        debugger.control(debug::Control::StepOut);
      }
    }
    if (event.kind == debug::Event::Kind::Snapshot) {
      ++stops;
      if (stops == 1) {
        require(event.location.file == source && event.location.line == 5, "stop at requested source line");
        stack = event.stack.size() >= 2 && event.stack.front().function == "work";
        locals = std::any_of(event.locals.begin(), event.locals.end(), [](const auto &item) {
          return item.first == "count" && item.second == "42";
        });
        debugger.breakpoints({});
      } else {
        debugger.send("stdin line\n");
        debugger.control(debug::Control::Continue);
      }
    }
    if (event.kind == debug::Event::Kind::State && event.status == debug::Status::Exited) exited = true;
  });
  require(breakpoint && removed && stack && locals && stops == 2, "GDB breakpoint synchronization, stack, locals and step out");
  if (output.find("42 arg with spaces;$ two words stdin line") == std::string::npos)
    throw std::runtime_error("GDB inferior arguments, environment and terminal: " + output);

  exited = false;
  debugger.start(launch, {{source, 5, 1}});
  poll([&](const debug::Event &event) {
    if (event.kind == debug::Event::Kind::Snapshot) debugger.control(debug::Control::Stop);
    if (event.kind == debug::Event::Kind::State && event.status == debug::Status::Exited) exited = true;
  });
}

void bearTest(const fs::path &root) {
  write(root / "Makefile", "all: source.o\nsource.o: source.c\n\t$(CC) -DTEST_CAPTURE -c source.c -o source.o\n");
  write(root / "source.c", "int main(void) { return 0; }\n");
  project::Jobs jobs;
  project::Request request;
  request.root = root;
  request.action = project::Action::Build;
  jobs.submit(request);
  const auto events = waitForJob(jobs);
  if (!events.back().success)
    for (const auto &event : events) std::cerr << event.text << '\n';
  require(events.back().success, "GNU Make build captured by real Bear");
  std::ifstream input(root / "compile_commands.json");
  const auto commands = nlohmann::json::parse(input);
  require(commands.is_array() && commands.size() == 1 &&
          commands[0].dump().find("-DTEST_CAPTURE") != std::string::npos, "Bear database has compile arguments");
  write(root / "source.c", "#error failed\n");
  request.action = project::Action::CaptureDatabase;
  jobs.submit(request);
  require(!waitForJob(jobs).back().success, "failed Bear capture reports failure");
  std::ifstream previous(root / "compile_commands.json");
  require(commands == nlohmann::json::parse(previous), "failed capture keeps the last good database");
}
}

void documentStateTest() {
  Doc doc;
  const std::unique_ptr<Fl_Text_Buffer> buffer = std::make_unique<Fl_Text_Buffer>();
  doc.text = buffer.get();
  const std::string source = "alpha\nbeta\ngamma\ndelta\n";
  buffer->text(source.c_str());
  doc.markSaved(source);
  const auto edited = [&](int pos, int inserted, int deleted) { doc.textEdited(pos, inserted, deleted); };
  require(!doc.modified && doc.lineAt(0) == 1, "clean document starts on line one");
  buffer->replace(0, 1, "A"); edited(0, 1, 1);
  require(doc.modified, "equal-length change marks the document modified");
  buffer->replace(0, 1, "a"); edited(0, 1, 1);
  require(!doc.modified, "reverting the only change restores the clean state");
  buffer->replace(6, 7, "B"); edited(6, 1, 1);
  buffer->replace(12, 13, "G"); edited(12, 1, 1);
  buffer->replace(12, 13, "a"); edited(12, 1, 1);
  require(doc.modified, "reverting one of two changes stays modified");
  buffer->replace(6, 7, "b"); edited(6, 1, 1);
  require(!doc.modified, "reverting both changes in any order restores the clean state");
  buffer->replace(6, 8, "bX"); edited(6, 2, 2);
  buffer->replace(12, 13, "G"); edited(12, 1, 1);
  buffer->replace(7, 8, "e"); edited(7, 1, 1);
  require(doc.modified, "a change whose first byte matches the saved text is still detected");
  buffer->replace(12, 13, "a"); edited(12, 1, 1);
  require(!doc.modified, "reverting the remaining change restores the clean state");

  buffer->replace(0, 0, "new\n"); edited(0, 4, 0);
  require(doc.modified && doc.lineAt(4) == 2 && doc.lineAt(16) == 4 && doc.lineAt(10) == 3 &&
          doc.lineAt(0) == 1 && doc.lineAt(21) == 5,
          "line lookup counts incrementally in both directions");
  buffer->replace(0, 4, ""); edited(0, 0, 4);
  require(!doc.modified && doc.lineAt(11) == 3 && doc.lineAt(17) == 4,
          "an edit before the cached position recounts from the start");
  buffer->replace(11, 11, "\n"); edited(11, 1, 0);
  require(doc.lineAt(11) == 3 && doc.lineAt(12) == 4, "a line break inserted at the cached position keeps its line");
  buffer->replace(11, 12, ""); edited(11, 0, 1);
  require(!doc.modified && doc.lineAt(11) == 3 && doc.lineAt(17) == 4, "removing it restores both lines");
  buffer->replace(22, 22, "!"); edited(22, 1, 0);
  buffer->replace(22, 23, ""); edited(22, 0, 1);
  require(!doc.modified, "inserting and deleting at the end restores the clean state");
}

int main(int argc, char **argv) {
#ifndef _WIN32
  std::signal(SIGPIPE, SIG_IGN);
#endif
  try {
    require(argc >= 2, "expected test case name");
    const std::string test = argv[1];
    TestDirectory directory;
    if (test == "settings") settingsTest(directory.root);
    else if (test == "workspace") workspaceTest(directory.root);
    else if (test == "document") documentStateTest();
    else if (test == "project") projectTest(directory.root);
    else if (test == "database") databaseTest(directory.root);
    else if (test == "toolchain" && argc == 4) toolchainTest(directory.root, fromU8(argv[2]), argv[3]);
    else if (test == "bear") bearTest(directory.root);
    else if (test == "debug" && argc == 4) debugTest(directory.root, fromU8(argv[2]), fromU8(argv[3]));
    else if (test == "language" || test == "missing-clangd") languageTest(directory.root, test == "language");
    else throw std::runtime_error("unknown test case");
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
