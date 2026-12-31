#include "compilation_index.hpp"

#include <clang-c/CXCompilationDatabase.h>

#include <algorithm>
#include <tuple>
#include <utility>

namespace {
std::string copy(CXString value) {
  const char *text = clang_getCString(value);
  std::string result = text ? text : "";
  clang_disposeString(value);
  return result;
}

bool header(const fs::path &path) {
  const auto extension = lowerAscii(u8(path.extension()));
  return extension == ".h" || extension == ".hh" || extension == ".hpp" ||
         extension == ".hxx" || extension == ".h++" || extension == ".ipp" ||
         extension == ".inl";
}

SourceLanguage explicitLanguage(std::string_view spelling) {
  if (spelling == "c++" || spelling == "c++-header" || spelling == "c++-cpp-output" ||
      spelling == "c++-module") return SourceLanguage::Cpp;
  if (spelling == "c" || spelling == "c-header" || spelling == "cpp-output") return SourceLanguage::C;
  return SourceLanguage::None;
}

fs::path nearestDatabase(const fs::path &source, const fs::path &root) {
  std::error_code error;
  for (auto directory = source.parent_path(); !directory.empty(); directory = directory.parent_path()) {
    if (fs::is_regular_file(directory / "compile_commands.json", error)) return directory;
    if (fs::is_regular_file(directory / "build" / "compile_commands.json", error))
      return directory / "build";
    if (directory == directory.root_path()) break;
  }
  if (fs::is_regular_file(root / "compile_commands.json", error)) return root;
  if (fs::is_regular_file(root / "build" / "compile_commands.json", error)) return root / "build";
  return {};
}

CompileCommand readCommand(CXCompileCommand command, const fs::path &database) {
  const auto directory = (database / fromU8(copy(clang_CompileCommand_getDirectory(command)))).lexically_normal();
  const auto source = (directory / fromU8(copy(clang_CompileCommand_getFilename(command)))).lexically_normal();
  CompileCommand result{directory, source, {}, sourceLanguage(source)};
  const unsigned count = clang_CompileCommand_getNumArgs(command);
  for (unsigned i = 0; i < count; ++i) {
    auto arg = copy(clang_CompileCommand_getArg(command, i));
    // Arguments that load executable plugins or compiler configuration are
    // inappropriate for automatic in-process parsing of editor buffers.
    if (arg == "-Xclang" || arg == "-Xpreprocessor" || arg == "-fplugin" || arg == "--config") {
      ++i;
      continue;
    }
    if (arg.rfind("-fplugin", 0) == 0 || arg.rfind("--config=", 0) == 0 ||
        arg.rfind("/clang:-fplugin", 0) == 0 || arg.rfind("/clang:-Xclang", 0) == 0 ||
        (!arg.empty() && arg.front() == '@'))
      continue;
    if (arg.rfind("-x", 0) == 0) {
      const auto language = arg.size() > 2 ? arg.substr(2) :
          i + 1 < count ? copy(clang_CompileCommand_getArg(command, i + 1)) : "";
      const auto mode = explicitLanguage(language);
      if (mode != SourceLanguage::None) result.language = mode;
      else if (language == "none") result.language = sourceLanguage(source);
    }
    result.arguments.push_back(std::move(arg));
  }
  ToolchainProbe::removeLaunchers(result.arguments);
  if (!result.arguments.empty()) {
    auto &compiler = result.arguments.front();
    const auto path = fromU8(compiler);
    if (path.has_parent_path() && path.is_relative()) compiler = u8(directory / path);
  }
  return result;
}

CompileCommand forHeader(CompileCommand command, const fs::path &headerPath) {
  std::vector<std::string> args;
  args.push_back(command.arguments.front());
  const auto driver = lowerAscii(u8(fromU8(args.front()).filename()));
  const bool clangCl = driver == "cl" || driver == "cl.exe" || driver == "clang-cl" ||
                       driver == "clang-cl.exe";
  if (clangCl) args.push_back(command.language == SourceLanguage::Cpp ? "/TP" : "/TC");
  else {
    args.push_back("-x");
    args.push_back(command.language == SourceLanguage::Cpp ? "c++-header" : "c-header");
  }
  for (size_t i = 1; i < command.arguments.size(); ++i) {
    const auto &arg = command.arguments[i];
    if (arg == "-x") {
      ++i;
      continue;
    }
    if (arg.starts_with("-x") &&
        (arg.substr(2) == "none" || explicitLanguage(std::string_view(arg).substr(2)) != SourceLanguage::None))
      continue;
    if (arg == "/TP" || arg == "/TC" || arg.rfind("/Tp", 0) == 0 || arg.rfind("/Tc", 0) == 0)
      continue;
    if ((command.directory / fromU8(arg)).lexically_normal() != command.source) args.push_back(arg);
  }
  args.push_back(u8(headerPath));
  command.arguments = std::move(args);
  return command;
}

size_t sharedDirectories(const fs::path &left, const fs::path &right) {
  auto a = left.begin(), b = right.begin();
  size_t depth = 0;
  while (a != left.end() && b != right.end() && *a == *b) {
    ++a;
    ++b;
    ++depth;
  }
  return depth;
}

bool matchesConfiguration(const CompileCommand &command, const std::string &configuration) {
  if (configuration.empty()) return false;
  constexpr std::string_view prefix = "-DCMAKE_INTDIR=";
  for (const auto &arg : command.arguments) {
    if (arg.rfind(prefix, 0) != 0) continue;
    auto value = arg.substr(prefix.size());
    value.erase(std::remove(value.begin(), value.end(), '"'), value.end());
    return value == configuration;
  }
  return false;
}
} // namespace

bool CompileCommand::operator==(const CompileCommand &other) const {
  return directory == other.directory && source == other.source &&
         arguments == other.arguments && language == other.language;
}

void CompilationIndex::workspace(fs::path rootPath, fs::path directory, std::string selectedConfiguration) {
  root = std::move(rootPath);
  overrideDirectory = std::move(directory);
  configuration = std::move(selectedConfiguration);
  sources.clear();
  databases.clear();
  probe.clear();
}

bool CompilationIndex::refresh(const fs::path &source) {
  if (source.empty()) return false;
  auto directory = overrideDirectory.empty() ? nearestDatabase(source, root) : overrideDirectory;
  const auto previous = sources.find(source);
  const bool switched = previous != sources.end() && previous->second != directory;
  sources[source] = directory;
  if (directory.empty()) return switched;

  const auto file = directory / "compile_commands.json";
  std::error_code error;
  const auto mtime = fs::last_write_time(file, error);
  auto &cache = databases[directory];
  if (error) {
    const bool removed = cache.loaded;
    if (removed) cache = {};
    return removed || switched;
  }
  const auto size = fs::file_size(file, error);
  if (error || size > 128 * 1024 * 1024) return switched;
  if (cache.loaded && cache.size == size && cache.mtime == mtime) return switched;

  CXCompilationDatabase_Error failure{};
  const auto input = clang_CompilationDatabase_fromDirectory(u8(directory).c_str(), &failure);
  if (!input) return switched; // A producer may still be writing; retain the last complete database.
  Database next;
  next.mtime = mtime;
  next.size = size;
  next.loaded = true;
  const auto commands = clang_CompilationDatabase_getAllCompileCommands(input);
  const auto count = clang_CompileCommands_getSize(commands);
  for (unsigned i = 0; i < count; ++i) {
    auto command = readCommand(clang_CompileCommands_getCommand(commands, i), directory);
    if (command.arguments.empty()) continue;
    const auto path = command.source;
    const auto previousCommand = next.commands.find(path);
    if (previousCommand != next.commands.end()) {
      if (matchesConfiguration(command, configuration) &&
          !matchesConfiguration(previousCommand->second, configuration))
        previousCommand->second = std::move(command);
      continue;
    }
    next.commands.emplace(path, std::move(command));
    if (!header(path)) {
      next.stems.emplace(path.stem(), path);
      next.directories.emplace(path.parent_path(), path);
    }
  }
  clang_CompileCommands_dispose(commands);
  clang_CompilationDatabase_dispose(input);
  const bool changed = cache.commands != next.commands;
  if (changed) cache = std::move(next);
  else {
    cache.mtime = mtime;
    cache.size = size;
    cache.loaded = true;
  }
  return changed || switched;
}

bool CompilationIndex::refreshToolchain() {
  if (!probe.expired()) return false;
  for (auto &[directory, database] : databases) database.prepared.clear();
  return true;
}

std::optional<CompileCommand> CompilationIndex::command(const fs::path &source) {
  const auto directory = sources.find(source);
  if (directory == sources.end()) return {};
  const auto database = databases.find(directory->second);
  if (database == databases.end()) return {};
  auto &cache = database->second;
  const auto withToolchain = [&](const CompileCommand &command) -> const CompileCommand & {
    auto [item, added] = cache.prepared.try_emplace(command.source, command);
    auto &prepared = item->second;
    if (added) {
      probe.augment(prepared.arguments, prepared.language, prepared.directory);
      // The parsers receive the discovered settings directly. Keep them from
      // loading another copy of a driver configuration at parse time.
      if (std::ranges::find(prepared.arguments, "--no-default-config") == prepared.arguments.end())
        prepared.arguments.insert(prepared.arguments.begin() + 1, "--no-default-config");
    }
    return prepared;
  };
  const auto file = source.lexically_normal();
  const auto exact = cache.commands.find(file);
  if (exact != cache.commands.end()) return withToolchain(exact->second);
  if (!header(file)) return {};

  fs::path best;
  const auto folder = file.parent_path();
  const auto preferred = sourceLanguage(file);
  auto score = [&](const fs::path &path) {
    return std::make_tuple(sharedDirectories(path.parent_path(), folder),
                           cache.commands.at(path).language == preferred);
  };
  auto consider = [&](const fs::path &path) {
    if (best.empty() || score(path) > score(best)) best = path;
  };
  const auto owners = cache.owners.find(file);
  if (owners != cache.owners.end())
    for (const auto &owner : owners->second) consider(owner);
  if (best.empty()) {
    const auto [begin, end] = cache.stems.equal_range(file.stem());
    for (auto item = begin; item != end; ++item) consider(item->second);
  }
  if (best.empty()) {
    const auto [begin, end] = cache.directories.equal_range(folder);
    for (auto item = begin; item != end; ++item) consider(item->second);
  }
  if (best.empty()) return {};
  return forHeader(withToolchain(cache.commands.at(best)), file);
}

void CompilationIndex::recordIncludes(const fs::path &source, const std::vector<fs::path> &files) {
  const auto directory = sources.find(source);
  if (directory == sources.end() || directory->second.empty()) return;
  const auto database = databases.find(directory->second);
  if (database == databases.end()) return;
  auto &cache = database->second;
  const auto owner = source.lexically_normal();
  if (!cache.commands.count(owner) || header(owner)) return;
  auto &previous = cache.includes[owner];
  for (const auto &path : previous) {
    auto entry = cache.owners.find(path);
    entry->second.erase(owner);
    if (entry->second.empty()) cache.owners.erase(entry);
  }
  previous.clear();
  for (const auto &file : files) {
    if (!header(file) || !file.is_absolute()) continue;
    const auto path = file.lexically_normal();
    cache.owners[path].insert(owner);
    previous.insert(path);
  }
}
