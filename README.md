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

For project-specific include paths, macros and language standards, configure
the project with a generator that exports a compilation database:

```sh
cmake -S /path/to/workspace -B /path/to/workspace/build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

cedit uses clangd's normal discovery and detects a `build/compile_commands.json`
when there is no database in the workspace root. Use **Compilation Database**
in the command palette to select another directory or return to automatic
discovery. clangd can also analyze standalone source files.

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
| Show shortcuts | `F1` |

Use the arrow keys to select items, `Enter` to open or run, and `Esc` to
close the picker. In the file tree, `Enter` also expands or collapses a directory.
Use **Change Shortcut** to set a binding such as `Ctrl+K` or `F9`; `None` clears
it, and an empty entry restores the default. Layout, font, and language
commands are also available from the command palette.

## Analysis and settings

libclang colors tokens from the current buffer using single-file parsing.
clangd handles project-aware errors and warnings from a single subprocess
with background indexing off. Editing and token coloring work without
clangd. For large buffers, token coloring is skipped above 1 MiB and
diagnostics above 2 MiB.

On Linux, cedit saves preferences to `$XDG_CONFIG_HOME/cedit/settings.json`
and session state to `$XDG_STATE_HOME/cedit/session.json`. The defaults are
`~/.config` and `~/.local/state` respectively. The interface language menu
currently offers English (US), and unavailable locales fall back to `en_US`.
