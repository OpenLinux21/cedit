#include "toolchain_probe.hpp"

#include "child_process.hpp"

#include <clang-c/Index.h>
#include <uv.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <set>
#include <span>
#include <string_view>
#include <thread>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace {
using namespace std::chrono_literals;

constexpr size_t outputLimit = 4 * 1024 * 1024;
constexpr size_t includeLimit = 256, defineLimit = 4096;

const char *nullDevice() {
#ifdef _WIN32
  return "NUL";
#else
  return "/dev/null";
#endif
}

std::string_view trim(std::string_view text) {
  const auto blank = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  return text;
}

std::string_view baseName(std::string_view path) {
  const auto separator = path.find_last_of("/\\");
  return separator == std::string_view::npos ? path : path.substr(separator + 1);
}

// Build launchers run the real compiler as another argument; query that one.
bool launcher(std::string_view name) {
  const auto lower = lowerAscii(std::string(name));
  return lower == "ccache" || lower == "sccache" || lower == "distcc" || lower == "icecc";
}

// MSVC-style drivers use a flag syntax the gcc query does not apply to.
bool microsoftDriver(std::string_view name) {
  const auto lower = lowerAscii(std::string(name));
  return lower == "cl" || lower == "cl.exe" || lower == "clang-cl" || lower == "clang-cl.exe";
}

size_t compilerPosition(const std::vector<std::string> &arguments) {
  size_t position = 0;
  while (position < arguments.size() && launcher(baseName(arguments[position]))) ++position;
  return position;
}

bool multilibOption(std::string_view arg) {
  return arg == "-m16" || arg == "-m32" || arg == "-m64" || arg == "-mx32";
}

bool executable(const fs::path &path) {
  std::error_code error;
  if (!fs::is_regular_file(path, error)) return false;
#ifdef _WIN32
  return true;
#else
  return access(path.c_str(), X_OK) == 0;
#endif
}

fs::path pathLookup(const std::string &name, const fs::path &workingDirectory) {
  const char *environments = std::getenv("PATH");
  if (!environments) return {};
#ifdef _WIN32
  constexpr char separator = ';';
#else
  constexpr char separator = ':';
#endif
  const std::string_view path(environments);
  for (size_t begin = 0; begin <= path.size();) {
    const auto end = path.find(separator, begin);
    const auto piece = path.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
    auto candidate = workingDirectory / fromU8(std::string(piece)) / name;
    if (executable(candidate)) return candidate;
#ifdef _WIN32
    candidate += ".exe";
    if (executable(candidate)) return candidate;
#endif
    if (end == std::string_view::npos) break;
    begin = end + 1;
  }
  return {};
}

fs::path resolveCompiler(const std::string &token, const fs::path &directory) {
  if (token.empty()) return {};
  const auto written = fromU8(token);
  if (written.is_absolute() || written.has_parent_path()) {
    const auto joined = directory / written;
    return executable(joined) ? joined : fs::path{};
  }
  return pathLookup(token, directory);
}

// Only forward options that select the preprocessor's language and toolchain.
// In particular, never replay project inputs, outputs, plugins or response files.
std::vector<std::string> probeOptions(const std::vector<std::string> &arguments) {
  constexpr std::string_view withValue[] = {
      "--sysroot", "-isysroot", "-target", "--target", "-arch", "-B", "-resource-dir",
      "--gcc-toolchain", "--gcc-install-dir", "-std", "-stdlib"};
  constexpr std::string_view joined[] = {
      "--sysroot=", "-isysroot", "--target=", "-target=", "-B", "-resource-dir=",
      "--gcc-toolchain=", "--gcc-install-dir=", "-std=", "-stdlib=", "-march=", "-mcpu=",
      "-mtune=", "-mabi=", "-mfpu=", "-mfloat-abi="};
  constexpr std::string_view switches[] = {
      "-ansi", "-mbig-endian", "-mlittle-endian", "--no-default-config",
      "-nostdinc", "-nostdinc++", "-nostdlibinc", "-nobuiltininc", "-ffreestanding",
      "-fhosted", "-pthread", "-fexceptions", "-fno-exceptions", "-frtti", "-fno-rtti",
      "-fshort-wchar", "-fshort-enums"};
  constexpr std::string_view skipValue[] = {
      "-x", "-D", "-U", "-I", "-isystem", "-iquote", "-idirafter", "-include", "-imacros",
      "-o", "-MF", "-MT", "-MQ", "-MJ", "-Xassembler", "-Xlinker"};
  std::vector<std::string> result;
  for (size_t i = 1; i < arguments.size(); ++i) {
    const std::string_view arg = arguments[i];
    if (arg == "--") break;
    if (std::ranges::find(skipValue, arg) != std::end(skipValue)) {
      ++i;
    } else if (arg == "-specs" || arg == "--specs") {
      ++i; // specs files can replace the driver's subprocesses
    } else if (std::ranges::find(withValue, arg) != std::end(withValue)) {
      if (i + 1 < arguments.size() && !arguments[i + 1].starts_with('@')) {
        result.push_back(arguments[i]);
        result.push_back(arguments[++i]);
      }
    } else if (multilibOption(arg) || std::ranges::find(switches, arg) != std::end(switches) ||
               std::ranges::any_of(joined, [&](auto prefix) { return arg.starts_with(prefix); })) {
      result.push_back(arguments[i]);
    }
  }
  return result;
}

// Drivers print their implicit configuration on stderr and all predefined
// macros on stdout when preprocessing an empty file in verbose mode. The
// wrapper executes the real compiler with its injected flags, so the answer
// reflects exactly what a real build would see.
bool runProbe(const fs::path &compiler, SourceLanguage language, const fs::path &directory,
              const std::vector<std::string> &flags, std::string &output, std::string &errors) {
  ChildProcess child;
  ChildProcess::Options options;
  options.captureErrors = true;
  options.processTree = true;
  options.environment.emplace("LC_ALL", "C");
  std::vector<std::string> arguments{u8(compiler)};
  arguments.insert(arguments.end(), flags.begin(), flags.end());
  arguments.insert(arguments.end(), {"-v", "-E", "-dM", "-x",
                                     language == SourceLanguage::Cpp ? "c++" : "c", nullDevice()});
  if (!child.start(arguments, directory, options)) return false;
  const auto deadline = std::chrono::steady_clock::now() + 4s;
  output.clear();
  errors.clear();
  for (;;) {
    output += child.poll();
    errors += child.takeErrors();
    if (output.size() + errors.size() > outputLimit || std::chrono::steady_clock::now() >= deadline) {
      child.terminate(true);
      return false;
    }
    if (child.finished()) break;
    std::this_thread::sleep_for(5ms);
  }
  const auto exit = child.exit();
  return exit && !exit->signal && exit->code == 0;
}

// The search list between the gcc-compatible markers is exactly what the
// driver would search after the command's own include flags.
void parseIncludes(const std::string &errors, const fs::path &directory,
                   std::vector<fs::path> &system, std::vector<fs::path> &quote) {
  static constexpr std::string_view quoteStart = "#include \"...\" search starts here:";
  static constexpr std::string_view systemStart = "#include <...> search starts here:";
  static constexpr std::string_view end = "End of search list.";
  static constexpr std::string_view framework = " (framework directory)";
  std::vector<fs::path> *paths = nullptr;
  for (size_t position = 0; position < errors.size() && system.size() + quote.size() < includeLimit;) {
    const auto newline = errors.find('\n', position);
    const auto line = trim(std::string_view(errors).substr(
        position, newline == std::string::npos ? std::string_view::npos : newline - position));
    position = newline == std::string::npos ? errors.size() : newline + 1;
    if (line == quoteStart || line == systemStart) {
      paths = line == quoteStart ? &quote : &system;
      continue;
    }
    if (!paths) continue;
    if (line == end) break;
    if (line.empty() || line.ends_with(framework)) continue;
    const auto path = directory / fromU8(std::string(line));
    if (std::ranges::find(*paths, path) == paths->end()) paths->push_back(path);
  }
}

std::string parseTarget(const std::string &errors) {
  const std::string_view text(errors);
  for (size_t position = 0; position < text.size();) {
    const auto newline = text.find('\n', position);
    const auto line = trim(text.substr(position,
        newline == std::string_view::npos ? std::string_view::npos : newline - position));
    position = newline == std::string_view::npos ? text.size() : newline + 1;
    if (!line.starts_with("Target:")) continue;
    const auto triple = trim(line.substr(7));
    if (triple.empty() || triple.find_first_of(" \t") != std::string_view::npos) return {};
    return std::string(triple);
  }
  return {};
}

// GCC reports shell-quoted driver arguments; Clang reports double-quoted
// frontend arguments. Parse only these two records, without shell expansion.
std::vector<std::string> driverArguments(const std::string &errors) {
  const std::string_view text(errors);
  constexpr std::string_view gccRecord = "COLLECT_GCC_OPTIONS=";
  for (size_t position = 0; position < text.size();) {
    const auto newline = text.find('\n', position);
    auto line = trim(text.substr(position, newline - position));
    position = newline == text.npos ? text.size() : newline + 1;
    const bool gcc = line.starts_with(gccRecord);
    if (gcc) line.remove_prefix(gccRecord.size());
    else if (!line.starts_with('"') || line.find(" -cc1 ") == line.npos) continue;

    std::vector<std::string> arguments;
    const char quote = gcc ? '\'' : '"';
    while (!line.empty()) {
      std::string argument;
      bool quoted = false;
      size_t i = 0;
      for (; i < line.size(); ++i) {
        const char ch = line[i];
        if (ch == quote) quoted = !quoted;
        else if (!quoted && (ch == ' ' || ch == '\t')) break;
        else if (ch == '\\' && (!gcc || !quoted) && i + 1 < line.size())
          argument += line[++i];
        else argument += ch;
      }
      if (quoted) return {};
      arguments.push_back(std::move(argument));
      line = trim(line.substr(i));
    }
    return arguments;
  }
  return {};
}

// Macros the running parser derives itself from its identity, the language
// mode and the target: injecting the queried driver's values would only
// disagree with libclang or clangd or produce redefinition noise. Everything
// outside this table passes through, which captures exactly what a driver or
// wrapper injected, such as _GNU_SOURCE or hardening definitions.
constexpr std::string_view derivedPrefixes[] = {
    "__clang", "__llvm",                     // parser identity
    "__GNUC", "__GNUG", "__GXX",             // GCC compatibility surface
    "__cplusplus", "__cpp_",                 // language mode and feature tests
    "__STDC", "__STRICT_ANSI",               // standard switches
    "__has_",                                // builtin predicate macros
    "__DATE", "__TIME", "__TIMESTAMP",       // volatile builtin values
    "__FILE", "__LINE", "__FUNCTION", "__PRETTY_FUNCTION", "__FUNCSIG", "__FUNCDNAME",
    "__BASE_FILE", "__FILE_NAME", "__INCLUDE_LEVEL__", "__VERSION",
    // Target description: follows from -target, which is passed explicitly.
    "__x86_64", "__amd64", "__i386", "__i486", "__i586", "__i686", "__ia64",
    "__ARM", "__arm", "__aarch64", "__thumb", "__riscv", "__mips", "__powerpc",
    "__ppc", "__sparc", "__s390", "__m68k", "__AVR", "__hppa", "__vax", "__xtensa",
    "__LP64", "_LP64", "__ILP32",
    "__SIZE", "__PTRDIFF", "__WCHAR", "__WINT", "__CHAR", "__SCHAR", "__SHRT",
    "__INT", "__UINT", "__LONG", "__SIGNED",
    "__FLT", "__DBL", "__LDBL", "__DEC", "__BFLT16", "__HFLOAT", "__BF16",
    "__SIG_ATOMIC", "__BIGGEST_ALIGNMENT", "__code_model", "__HAVE_", "__SEG",
    "__BYTE_ORDER", "__ORDER", "__FLOAT_WORD_ORDER", "__LITTLE_ENDIAN", "__BIG_ENDIAN",
    "__SSE", "__MMX", "__AVX", "__FMA", "__F16C", "__BMI", "__LZCNT", "__POPCNT",
    "__RDRND", "__RDSEED", "__AES", "__PCLMUL", "__SHA", "__FXSR", "__XSAVE",
    "__RTM", "__HLE", "__PRFCHW", "__ADX", "__CLFLUSHOPT", "__CLWB", "__CLDEMOTE",
    "__GFNI", "__VAES", "__KL", "__WIDEKL", "__PKEY", "__SGX", "__WAITPKG",
    "__MOVDIR", "__MWAITX", "__PCONFIG", "__SEV", "__TBM", "__SVM", "__TSX",
    "__AMX", "__ENQCMD", "__NEON", "__SVE", "__MVE", "__k8", "__Athlon",
    // Platform and object format: follows from the target as well.
    "__ELF", "__MACH", "__APPLE", "__ENVIRONMENT", "__DARWIN", "__gnu",
    "__unix", "__linux", "__CYGWIN", "__MINGW", "__WINNT", "__WIN32", "__WIN64",
    "_WIN32", "_WIN64",
    // Code generation switches the probe did not run with.
    "__pic", "__PIC", "__PIE", "__pie", "__CODE_MODEL", "__NO_INLINE", "__OPTIMIZE",
    "__FINITE_MATH", "__NO_MATH", "__DEPRECATED", "__EXCEPTIONS", "__RTTI",
    "__SANITIZE", "__COVERAGE", "__PROFILE",
    "__REGISTER_PREFIX", "__USER_LABEL_PREFIX", "__GCC", "__ATOMIC", "__PRAGMA",
    // A glibc-only force-include whose guard alone carries none of its content.
    "_STDC_PREDEF_H", "__GLIBCXX",
};

constexpr std::string_view derivedNames[] = {"unix", "linux"};

bool derivedMacro(std::string_view name) {
  for (const auto &prefix : derivedPrefixes)
    if (name.starts_with(prefix)) return true;
  for (const auto &exact : derivedNames)
    if (name == exact) return true;
  return false;
}

// Both "-DNAME=..." and the separated "-D" "NAME=..." forms carry the name.
std::string_view macroName(std::string_view flag) {
  if (flag.starts_with("-D") || flag.starts_with("-U")) flag.remove_prefix(2);
  const auto end = flag.find_first_of("=(");
  return flag.substr(0, end == std::string_view::npos ? flag.size() : end);
}

std::vector<std::string> probeEnvironment() {
  uv_env_item_t *items = nullptr;
  int count = 0;
  if (uv_os_environ(&items, &count) != 0) return {};
  std::vector<std::string> result;
  result.reserve(count);
  for (int i = 0; i < count; ++i)
    result.push_back(std::string(items[i].name) + "=" + items[i].value);
  uv_os_free_environ(items, count);
  std::ranges::sort(result);
  return result;
}

// gcc defaults and clang defaults disagree (gnu++20 versus gnu++17, for
// example); a command without -std is parsed with the driver's choice only if
// the running parser knows that spelling.
struct StandardName {
  unsigned long long value;
  std::string_view gnu, strict;
  int parser;
};
constexpr StandardName cxxStandards[] = {
    {199711, "gnu++98", "c++98", 0},  {201103, "gnu++11", "c++11", 0},
    {201402, "gnu++14", "c++14", 0},  {201703, "gnu++17", "c++17", 0},
    {201709, "gnu++17", "c++17", 0},  {202002, "gnu++20", "c++20", 11},
    {202302, "gnu++23", "c++23", 17}, {202400, "gnu++26", "c++26", 19},
    {202500, "gnu++26", "c++26", 19},
};
constexpr StandardName cStandards[] = {
    {199901, "gnu99", "c99", 0},  {201112, "gnu11", "c11", 0},
    {201710, "gnu17", "c17", 0},  {202311, "gnu23", "c23", 18},
};

std::string standardName(SourceLanguage language, bool strict, unsigned long long value, int parser) {
  const std::span<const StandardName> table =
      language == SourceLanguage::Cpp ? std::span<const StandardName>(cxxStandards)
                                      : std::span<const StandardName>(cStandards);
  for (const auto &entry : table) {
    if (entry.value != value || parser < entry.parser) continue;
    return std::string(strict ? entry.strict : entry.gnu);
  }
  return {};
}

int parserMajorVersion() {
  static const int major = [] {
    CXString version = clang_getClangVersion();
    const char *spelling = clang_getCString(version);
    const std::string owned = spelling ? spelling : "";
    clang_disposeString(version); // copy before disposing; the view would dangle
    const std::string_view text = owned;
    const auto marker = text.find("version");
    if (marker == std::string_view::npos) return 0;
    size_t begin = marker, end = 0;
    while (begin < text.size() && (text[begin] < '0' || text[begin] > '9')) ++begin;
    end = begin;
    while (end < text.size() && text[end] >= '0' && text[end] <= '9') ++end;
    return begin == end ? 0 : std::atoi(std::string(text.substr(begin, end - begin)).c_str());
  }();
  return major;
}

void parseDefines(const std::string &output, SourceLanguage language,
                  std::vector<std::string> &defines, std::string &standard) {
  const std::string_view text(output);
  const int parser = parserMajorVersion();
  unsigned long long cplusplus = 0, version = 0;
  bool strict = false;
  for (size_t position = 0; position < text.size() && defines.size() < defineLimit;) {
    const auto newline = text.find('\n', position);
    const auto line = trim(text.substr(position,
        newline == std::string_view::npos ? std::string_view::npos : newline - position));
    position = newline == std::string_view::npos ? text.size() : newline + 1;
    if (!line.starts_with("#define")) continue;
    const auto rest = trim(line.substr(7));
    size_t nameEnd = 0;
    while (nameEnd < rest.size() && (std::isalnum(static_cast<unsigned char>(rest[nameEnd])) ||
                                     rest[nameEnd] == '_'))
      ++nameEnd;
    if (!nameEnd) continue;
    const auto name = rest.substr(0, nameEnd);
    const bool functionLike = nameEnd < rest.size() && rest[nameEnd] == '(';
    if (name == "__cplusplus" || name == "__STDC_VERSION__") {
      size_t digits = 0;
      const auto value = functionLike ? std::string_view{} : trim(rest.substr(nameEnd));
      while (digits < value.size() && value[digits] >= '0' && value[digits] <= '9') ++digits;
      if (name == "__cplusplus") cplusplus = digits ? std::strtoull(std::string(value.substr(0, digits)).c_str(), nullptr, 10) : 0;
      else version = digits ? std::strtoull(std::string(value.substr(0, digits)).c_str(), nullptr, 10) : 0;
      continue;
    }
    if (name == "__STRICT_ANSI__") {
      strict = true;
      continue;
    }
    if (derivedMacro(name)) continue;
    if (functionLike) {
      unsigned depth = 1;
      size_t scan = nameEnd + 1;
      while (scan < rest.size() && depth) {
        if (rest[scan] == '(') ++depth;
        if (rest[scan] == ')') --depth;
        ++scan;
      }
      if (depth) continue; // unbalanced garbage
      defines.push_back("-D" + std::string(rest.substr(nameEnd, scan - nameEnd)) + "=" +
                        std::string(trim(rest.substr(scan))));
    } else {
      defines.push_back("-D" + std::string(name) + "=" + std::string(trim(rest.substr(nameEnd))));
    }
  }
  standard = standardName(language, strict, language == SourceLanguage::Cpp ? cplusplus : version, parser);
}
} // namespace

ToolchainProbe::Compiler ToolchainProbe::identify(const std::string &token, const fs::path &directory) {
  const auto path = resolveCompiler(token, directory);
  if (path.empty()) return {};
  uv_fs_t request{};
  const int status = uv_fs_stat(nullptr, &request, u8(path).c_str(), nullptr);
  const auto info = request.statbuf;
  uv_fs_req_cleanup(&request);
  if (status < 0) return {};
  return {path, info.st_dev, info.st_ino, info.st_size, info.st_mtim.tv_sec, info.st_mtim.tv_nsec};
}

ToolchainProbe::Knowledge ToolchainProbe::probe(Compiler compiler, const fs::path &directory,
                                                SourceLanguage language, const std::vector<std::string> &options) {
  Knowledge entry;
  entry.compiler = std::move(compiler);
  if (entry.compiler.path.empty()) return entry;
  std::string output, errors;
  if (!runProbe(entry.compiler.path, language, directory, options, output, errors)) return entry;
  entry.ok = true;
  parseIncludes(errors, directory, entry.includes, entry.quoteIncludes);
  entry.target = parseTarget(errors);
  parseDefines(output, language, entry.defines, entry.standard);
  const auto driver = driverArguments(errors);
  std::vector<std::string> macroOptions;
  std::set<std::string> macroNames;
  for (size_t i = 0; i < driver.size(); ++i) {
    const auto &flag = driver[i];
    if (flag == "-nostdinc" || flag == "-nostdinc++" || flag == "-nobuiltininc")
      entry.searchOptions.push_back(flag);
    else if (flag == "-nostdsysteminc") entry.searchOptions.push_back("-nostdlibinc");
    else if (multilibOption(flag)) entry.multilib = flag;
    else if (flag.starts_with("--sysroot=")) entry.sysroot = flag.substr(10);
    else if (i + 1 == driver.size()) break;
    else if (flag == "-triple") entry.target = driver[++i];
    else if (flag == "--sysroot" || flag == "-isysroot") entry.sysroot = driver[++i];
    else if (flag == "-include" || flag == "-imacros")
      entry.forcedIncludes.emplace_back(flag, driver[++i]);
    else if (flag == "-D" || flag == "-U") {
      macroOptions.push_back(flag + driver[++i]);
      macroNames.emplace(macroName(macroOptions.back()));
    }
  }
  // Definitions produced by a forced header (including its include guard)
  // must come from parsing that header, not from predefining its contents.
  if (!entry.forcedIncludes.empty()) entry.defines.clear();
  else std::erase_if(entry.defines, [&](const auto &define) {
    return macroNames.contains(std::string(macroName(define)));
  });
  entry.defines.insert(entry.defines.end(), macroOptions.begin(), macroOptions.end());
  return entry;
}

std::vector<std::string> ToolchainProbe::implicitFlags(const std::vector<std::string> &arguments,
                                                        const Knowledge &knowledge,
                                                        const fs::path &directory) const {
  if (!knowledge.ok) return {};
  std::vector<std::string> flags;
  std::set<fs::path> explicitSystem, explicitQuote;
  std::set<std::string_view> explicitMacros;
  std::set<std::pair<std::string, std::string>> explicitForced;
  bool explicitTarget = false, explicitStandard = false;
  bool explicitSysroot = false, explicitMultilib = false;
  for (size_t i = 1; i < arguments.size(); ++i) {
    const std::string_view arg = arguments[i];
    if (arg == "--") break;
    if (arg.starts_with("-D") || arg.starts_with("-U")) {
      if (arg.size() > 2) explicitMacros.insert(macroName(arg));
      else if (i + 1 < arguments.size()) explicitMacros.insert(macroName(arguments[++i]));
      continue;
    }
    if ((arg == "-include" || arg == "-imacros") && i + 1 < arguments.size()) {
      explicitForced.emplace(arg, arguments[++i]);
      continue;
    }
    if (arg.starts_with("-isystem") || arg.starts_with("-idirafter") || arg.starts_with("-iquote")) {
      const auto option = arg.starts_with("-isystem") ? std::string_view("-isystem") :
                          arg.starts_with("-idirafter") ? std::string_view("-idirafter") : "-iquote";
      auto value = arg.substr(option.size());
      if (value.empty() && i + 1 < arguments.size()) value = arguments[++i];
      auto &paths = option == "-iquote" ? explicitQuote : explicitSystem;
      if (!value.empty()) paths.insert((directory / fromU8(std::string(value))).lexically_normal());
      continue;
    }
    explicitTarget |= arg == "-target" || arg == "--target" || arg.starts_with("--target=") ||
                      arg.starts_with("-target=") || arg == "-arch";
    explicitStandard |= arg == "-std" || arg.starts_with("-std=") || arg == "-ansi";
    explicitSysroot |= arg == "--sysroot" || arg.starts_with("--sysroot=") || arg.starts_with("-isysroot");
    explicitMultilib |= multilibOption(arg);
  }
  flags.reserve(2 * knowledge.includes.size() + knowledge.defines.size() + 3);
  const auto appendIncludes = [&](const auto &paths, const auto &explicitPaths, const char *option) {
    for (const auto &include : paths) {
      if (explicitPaths.contains(include.lexically_normal())) continue;
      flags.push_back(option);
      flags.push_back(u8(include));
    }
  };
  appendIncludes(knowledge.quoteIncludes, explicitQuote, "-iquote");
  appendIncludes(knowledge.includes, explicitSystem, "-isystem");
  for (const auto &define : knowledge.defines)
    if (!explicitMacros.contains(macroName(define))) flags.push_back(define);
  for (const auto &[option, path] : knowledge.forcedIncludes) {
    if (explicitForced.contains({option, path})) continue;
    flags.push_back(option);
    flags.push_back(path);
  }
  for (const auto &option : knowledge.searchOptions)
    if (std::ranges::find(arguments, option) == arguments.end()) flags.push_back(option);
  if (!knowledge.sysroot.empty() && !explicitSysroot) flags.push_back("--sysroot=" + knowledge.sysroot);
  if (!knowledge.multilib.empty() && !explicitMultilib) flags.push_back(knowledge.multilib);
  if (!knowledge.target.empty() && !explicitTarget) {
    flags.push_back("-target");
    flags.push_back(knowledge.target);
  }
  if (!knowledge.standard.empty() && !explicitStandard) flags.push_back("-std=" + knowledge.standard);
  return flags;
}

void ToolchainProbe::removeLaunchers(std::vector<std::string> &arguments) {
  arguments.erase(arguments.begin(), arguments.begin() + compilerPosition(arguments));
}

void ToolchainProbe::augment(std::vector<std::string> &arguments, SourceLanguage language,
                              const fs::path &directory) {
  if (arguments.empty() || language == SourceLanguage::None ||
      microsoftDriver(baseName(arguments.front()))) return;
  Key key{arguments.front(), directory, language, probeOptions(arguments)};
  auto item = cache.find(key);
  if (item == cache.end()) {
    auto knowledge = probe(identify(arguments.front(), directory), directory, language, std::get<3>(key));
    item = cache.emplace(std::move(key), std::move(knowledge)).first;
  }
  const auto &entry = item->second;
  if (!entry.compiler.path.empty()) arguments.front() = u8(entry.compiler.path);
  const auto flags = implicitFlags(arguments, entry, directory);
  arguments.insert(std::ranges::find(arguments, "--"), flags.begin(), flags.end());
}

bool ToolchainProbe::expired() {
  auto current = probeEnvironment();
  if (current != environment) {
    environment = std::move(current);
    const bool hadEntries = !cache.empty();
    cache.clear();
    return hadEntries;
  }
  bool expired = false;
  std::map<std::pair<std::string, fs::path>, Compiler> compilers;
  for (auto item = cache.begin(); item != cache.end();) {
    const auto &[token, directory, language, options] = item->first;
    auto [compiler, added] = compilers.try_emplace({token, directory});
    if (added) compiler->second = identify(token, directory);
    if (compiler->second != item->second.compiler) {
      item = cache.erase(item);
      expired = true;
    } else {
      ++item;
    }
  }
  return expired;
}

void ToolchainProbe::clear() { cache.clear(); }
