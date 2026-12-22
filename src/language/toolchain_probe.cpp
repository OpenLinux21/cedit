#include "toolchain_probe.hpp"

#include "child_process.hpp"

#include <clang-c/Index.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <set>
#include <span>
#include <string_view>
#include <thread>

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

fs::path pathLookup(const std::string &name) {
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
    std::error_code error;
    auto directory = fromU8(std::string(piece));
    if (directory.empty()) directory = fs::current_path(error); // an empty PATH entry means here
    if (directory.empty()) break;
    auto candidate = directory / name;
    if (fs::is_regular_file(candidate, error)) return candidate.lexically_normal();
#ifdef _WIN32
    candidate += ".exe";
    if (fs::is_regular_file(candidate, error)) return candidate.lexically_normal();
#endif
    if (end == std::string_view::npos) break;
    begin = end + 1;
  }
  return {};
}

fs::path resolveCompiler(const std::string &token, const fs::path &directory) {
  if (token.empty()) return {};
  const auto written = fromU8(token);
  std::error_code error;
  if (written.is_absolute()) return fs::is_regular_file(written, error) ? written : fs::path{};
  if (written.has_parent_path()) {
    const auto joined = (directory.empty() ? written : directory / written).lexically_normal();
    return fs::is_regular_file(joined, error) ? joined : fs::path{};
  }
  return pathLookup(token);
}

// Drivers print their implicit configuration on stderr and all predefined
// macros on stdout when preprocessing an empty file in verbose mode. The
// wrapper executes the real compiler with its injected flags, so the answer
// reflects exactly what a real build would see.
bool runProbe(const fs::path &compiler, SourceLanguage language, const fs::path &directory,
              std::string &output, std::string &errors) {
  ChildProcess child;
  ChildProcess::Options options;
  options.captureErrors = true;
  const std::vector<std::string> arguments{u8(compiler), "-v", "-E", "-dM", "-x",
                                           language == SourceLanguage::Cpp ? "c++" : "c",
                                           nullDevice()};
  if (!child.start(arguments, directory, options)) return false;
  const auto deadline = std::chrono::steady_clock::now() + 4s;
  output.clear();
  errors.clear();
  for (;;) {
    output += child.poll();
    errors += child.takeErrors();
    if (child.finished()) break;
    if (output.size() + errors.size() > outputLimit || std::chrono::steady_clock::now() >= deadline) {
      child.terminate(true);
      return false;
    }
    std::this_thread::sleep_for(5ms);
  }
  const auto exit = child.exit();
  return exit && !exit->signal && exit->code == 0;
}

// The search list between the gcc-compatible markers is exactly what the
// driver would search after the command's own include flags.
std::vector<fs::path> parseIncludes(const std::string &errors, const fs::path &directory) {
  static constexpr std::string_view begin = "#include <...> search starts here:";
  static constexpr std::string_view end = "End of search list.";
  static constexpr std::string_view framework = " (framework directory)";
  std::vector<fs::path> paths;
  std::set<fs::path> seen;
  bool collecting = false;
  for (size_t position = 0; position < errors.size() && paths.size() < includeLimit;) {
    const auto newline = errors.find('\n', position);
    const auto line = trim(std::string_view(errors).substr(
        position, newline == std::string::npos ? std::string_view::npos : newline - position));
    position = newline == std::string::npos ? errors.size() : newline + 1;
    if (!collecting) {
      collecting = line == begin;
      continue;
    }
    if (line == end) break;
    if (line.empty() || line.ends_with(framework)) continue;
    auto path = fromU8(std::string(line));
    if (!path.is_absolute()) path = directory / path;
    path = path.lexically_normal();
    if (seen.insert(path).second) paths.push_back(std::move(path));
  }
  return paths;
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
  if (flag.starts_with("-D")) flag.remove_prefix(2);
  const auto end = flag.find_first_of("=(");
  return flag.substr(0, end == std::string_view::npos ? flag.size() : end);
}

bool definesMacro(const std::vector<std::string> &arguments, std::string_view name) {
  for (size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] == "-D") {
      if (i + 1 < arguments.size() && macroName(arguments[i + 1]) == name) return true;
    } else if (arguments[i].rfind("-D", 0) == 0 && macroName(arguments[i]) == name) {
      return true;
    }
  }
  return false;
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

ToolchainProbe::Knowledge ToolchainProbe::probe(const fs::path &compiler, const std::string &token,
                                                const fs::path &directory,
                                                SourceLanguage language) const {
  Knowledge entry;
  entry.token = token;
  entry.directory = directory;
  entry.compiler = compiler;
  entry.probed = true;
  std::string output, errors;
  if (!runProbe(compiler, language, directory, output, errors)) return entry;
  entry.ok = true;
  entry.includes = parseIncludes(errors, directory);
  entry.target = parseTarget(errors);
  parseDefines(output, language, entry.defines, entry.standard);
  return entry;
}

std::vector<std::string> ToolchainProbe::implicitFlags(const std::vector<std::string> &arguments,
                                                       const Knowledge &knowledge) const {
  if (!knowledge.ok) return {};
  std::vector<std::string> flags;
  flags.reserve(2 * knowledge.includes.size() + knowledge.defines.size() + 3);
  // -isystem keeps project -I directories ahead of the toolchain's own paths.
  for (const auto &include : knowledge.includes) {
    bool duplicate = false;
    for (size_t i = 0; i + 1 < arguments.size(); ++i)
      if (arguments[i] == "-isystem" && fromU8(arguments[i + 1]) == include) {
        duplicate = true;
        break;
      }
    if (!duplicate) {
      flags.push_back("-isystem");
      flags.push_back(u8(include));
    }
  }
  for (const auto &define : knowledge.defines)
    if (!definesMacro(arguments, macroName(define))) flags.push_back(define);
  bool explicitTarget = false, explicitStandard = false;
  for (const auto &argument : arguments) {
    explicitTarget |= argument == "-target" || argument == "--target" ||
                      argument.rfind("--target=", 0) == 0 || argument == "-m32" ||
                      argument == "-m64" || argument == "-arch";
    explicitStandard |= argument == "-std" || argument.rfind("-std=", 0) == 0 || argument == "-ansi";
  }
  if (!knowledge.target.empty() && !explicitTarget) {
    flags.push_back("-target");
    flags.push_back(knowledge.target);
  }
  if (!knowledge.standard.empty() && !explicitStandard) flags.push_back("-std=" + knowledge.standard);
  return flags;
}

std::vector<std::string> ToolchainProbe::implicitArguments(const std::vector<std::string> &arguments,
                                                           SourceLanguage language,
                                                           const fs::path &directory) {
  if (language == SourceLanguage::None) return {};
  const auto position = compilerPosition(arguments);
  if (position >= arguments.size() || microsoftDriver(baseName(arguments[position]))) return {};
  const auto &token = arguments[position];
  const auto compiler = resolveCompiler(token, directory);
  if (compiler.empty()) return {};
  std::error_code error;
  const auto size = fs::file_size(compiler, error);
  if (error) return {};
  const auto mtime = fs::last_write_time(compiler, error);
  if (error) return {};
  auto &entry = cache[{compiler, language}];
  if (!entry.probed || entry.size != size || entry.mtime != mtime) {
    entry = probe(compiler, token, directory, language);
    entry.size = size;
    entry.mtime = mtime;
  }
  return implicitFlags(arguments, entry);
}

bool ToolchainProbe::expired() {
  bool expired = false;
  for (auto item = cache.begin(); item != cache.end();) {
    const auto &entry = item->second;
    std::error_code error;
    const auto size = fs::file_size(entry.compiler, error);
    const auto mtime = error ? fs::file_time_type{} : fs::last_write_time(entry.compiler, error);
    if (error || size != entry.size || mtime != entry.mtime ||
        resolveCompiler(entry.token, entry.directory) != entry.compiler) {
      item = cache.erase(item);
      expired = true;
    } else {
      ++item;
    }
  }
  return expired;
}

void ToolchainProbe::clear() { cache.clear(); }
