# cedit

cedit is a small keyboard-first C/C++ IDE with a FLTK editor, a workspace tree,
tabbed documents, syntax colors, and live diagnostics. It preserves UTF-8 BOM
and CRLF when editing existing files.

## Build and run

Install CMake 3.20+, a C++17 toolchain, FLTK 1.4 development files, the
libclang headers and library (with Clang's CMake package), libuv, and
nlohmann-json. Install `clangd` on `PATH` for live diagnostics. On Fedora the
development packages include `fltk-devel`, `fltk-fluid`, `clang-devel`,
`libuv-devel`, and `json-devel`; clangd is in `clang-tools-extra`.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/cedit /path/to/workspace
```

You can also pass a source file. With no argument, cedit opens the last
accessible workspace or the current directory.

Use `cmake --install build --prefix /path/to/prefix` to install, or
`cpack --config build/CPackConfig.cmake -B build` to create a runtime archive.
The archive uses the system's shared libraries.

## Project builds and debugging

Open the project root as a workspace. cedit recognizes CMake and GNU Make,
preferring CMake when both are present. **Project → Build Configuration**
selects Debug or Release and sets the build directory, target, toolchain and
build variables independently of **Run Profiles**.

- **CMake:** configure once to load targets, sources, dependencies and artifacts
  from the CMake File API. By default cedit uses `.cedit/build/Debug` and
  `.cedit/build/Release`. Select Ninja or a Makefiles generator to export a
  compilation database. Set a different build directory when changing an
  existing directory's generator or switching to an incompatible toolchain.
- **GNU Make:** use **Configure or Enumerate Targets** to query Make's own
  database. With Bear on `PATH`, builds capture compilation commands if no
  database exists. **Refresh Compilation Database** forces recipes for a new
  capture and preserves the previous database on failure. Build variables, including `CONFIG=Debug` or
  `CONFIG=Release`, take effect only if the Makefile uses them. Use a separate
  output directory if the project supports one, or clean between incompatible
  configs. For targets where the output differs from the target name, set the
  executable path in a run profile.
- A named **Run Profile** can supply a target or executable path, a working
  directory, one argument per line, and environment overrides. **Build and
  Run** starts the program after a successful incremental build. The task log
  shows stdout/stderr, elapsed time and exit status; select a compiler message
  to open its source location. Use **Cancel Task** to stop the task.
- **Debug → Build and Debug** uses the active run profile and GDB/MI. Use a build
  with debug symbols. Toggle breakpoints in the editor, use the Debug menu to
  pause, continue or step, and inspect the call stack and locals when paused.
  The task log accepts program input. Integrated GDB terminals require a POSIX
  platform; GDB must be on `PATH`.

## Keyboard

| Action | Default shortcut |
|---|---|
| Search and run a command | `Ctrl+Shift+P` |
| Quick open by name or workspace-relative path | `Ctrl+P` |
| Cycle focus through the file tree, editor and visible problems | `F6` / `Shift+F6` |
| Check syntax now | `F7` |
| Next / previous diagnostic | `F8` / `Shift+F8` |
| Show / hide problems | `Ctrl+J` |
| Next / previous tab | `Ctrl+Tab` / `Ctrl+Shift+Tab` |
| Close tab | `Ctrl+W` |
| Build / build and run | `F9` / `Ctrl+F9` |
| Build and debug | `Shift+F9` |
| Toggle breakpoint / continue | `Ctrl+F8` / `Ctrl+F10` |
| Step over / into / out | `F10` / `F11` / `Shift+F11` |
| Show shortcuts | `F1` |

Use the arrow keys to select items, `Enter` to open or run, and `Esc` to
close the picker. In the file tree, `Enter` also expands or collapses a directory.
Use **Change Shortcut** to set a binding such as `Ctrl+K` or `F9`; `None` clears
it, and an empty entry restores the default. Layout, font, and language
commands are also available from the command palette.

## Analysis and settings

libclang colors tokens from the current buffer. It shares the active project's
compilation commands with clangd, including working directories, include paths,
macros and language modes. Headers use an observed including source file when
available, then nearby matching sources. Open files are reanalyzed when the
database changes. Use **Compilation Database** in the command palette to
override discovery, or to return to the active build or a workspace database in
the root or `build/`.

clangd handles errors and warnings in a single subprocess with background
indexing off. Editing and fallback token coloring work without clangd, a build
tool or a database. Token coloring is skipped above 1 MiB and diagnostics above
2 MiB.

On Linux, cedit saves preferences to `$XDG_CONFIG_HOME/cedit/settings.json`
and session state to `$XDG_STATE_HOME/cedit/session.json`. The defaults are
`~/.config` and `~/.local/state` respectively. The interface language menu
offers English (US) and Chinese (Simplified); unavailable locales fall back to
`en_US`.
