# cedit

cedit is a small keyboard-first C/C++ IDE with a FLTK editor, a workspace tree,
tabbed documents, syntax colors, and live diagnostics. It preserves UTF-8 BOM
and CRLF when editing existing files.

## Build and run

Install CMake 3.20+, a C++20 toolchain, FLTK 1.4 development files with PNG support, the
libclang headers and library (with Clang's CMake package), libuv,
nlohmann-json, and libvterm 0.3+ (`pkg-config`) on Linux. Install `clangd` on
`PATH` for live diagnostics. On Fedora the
development packages include `fltk-devel`, `fltk-fluid`, `clang-devel`,
`libuv-devel`, `json-devel`, and `libvterm-devel`; clangd is in `clang-tools-extra`.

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

Interface icons: [FamFamFam Silk 1.3 by Mark James](http://www.famfamfam.com/lab/icons/silk/),
[CC BY 2.5](https://creativecommons.org/licenses/by/2.5/). The unmodified PNGs
in `src/ui/icons` come from [legacy-icons/famfamfam-silk at d6056f5](https://github.com/legacy-icons/famfamfam-silk/tree/d6056f5c28e46c28403888ab7c013aced3928ec8/src).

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
| Find text across workspace files | `Ctrl+Alt+F` |
| Search symbols in the current C/C++ file | `Ctrl+Alt+O` |
| Go to definition (clangd) / go back | `F12` / `Alt+Left` |
| Toggle folding at the current block header | `Ctrl+Shift+F12` |
| Cycle focus through the file tree, editor and visible problems | `F6` / `Shift+F6` |
| Check syntax now | `F7` |
| Next / previous diagnostic | `F8` / `Shift+F8` |
| Show / hide problems | `Ctrl+J` |
| Show / hide terminal | `Ctrl+Backtick` |
| Next / previous tab | `Ctrl+Tab` / `Ctrl+Shift+Tab` |
| Close tab | `Ctrl+W` |
| Build / build and run | `F9` / `Ctrl+F9` |
| Build and debug | `Shift+F9` |
| Toggle breakpoint / continue | `Ctrl+F8` / `Ctrl+F10` |
| Step over / into / out | `F10` / `F11` / `Shift+F11` |
| Show shortcuts | `F1` |

Use the arrow keys to select items, `Enter` to open or run, and `Esc` to
close the picker. In the file tree, `Enter` also expands or collapses a directory.
**Find in Files** searches saved UTF-8 files for exact text and optionally filters
by part of the workspace-relative path. Git repositories exclude ignored
untracked files when Git is available. Save any edits to a file before opening
its search results. Use `Enter` or double-click to open a match, and `Esc` to cancel.
The tree follows the active file and shows Git status codes when Git is available.
Drag editor tabs to reorder them, middle-click to close a tab, or right-click
for tab actions. Click a directory in the breadcrumb to reveal it in the tree.
Click the fold marker beside a C/C++ block to hide its interior lines. Editing
restores the full buffer; jumps reveal any folded lines at their destination.
Click the left edge of the editor gutter to toggle a breakpoint.
Use **Change Shortcut** to set a binding such as `Ctrl+K` or `F9`; `None` clears
it, and an empty entry restores the default. Layout, font, and language
commands are also available from the command palette.

## Integrated terminal (Linux)

Use **Terminal** in the bottom toolbar or press Ctrl+backtick. The first open
starts a shell in the project root (or HOME when there is no project). Use
**Open Terminal Here** from the file tree for another directory, or **+** and
**Choose Shell** for additional sessions. Drag the divider to resize the pane.
Hiding it or switching to Problems or Build leaves the session running; closing
its tab ends the session. A restarted IDE starts with no terminal sessions.

Use **Ctrl+Shift+Page Up/Down** to switch terminal tabs. With the terminal
focused, Ctrl+C and other control keys go to the running
program. Use **Ctrl+Shift+C/V** to copy/paste, **Ctrl+Shift+F** to search earlier
output, **Shift+Page Up/Down** to scroll, and **Ctrl+mouse wheel** or
**Ctrl+plus/minus/0** to zoom. Hold Shift to select text when a program has
enabled mouse reporting. OSC 8 HTTP(S) links open only on Ctrl+click or from the
context menu. Link annotations on the live screen are discarded when the grid
reflows; OSC 52 clipboard access is disabled.

**Edit → Settings → Terminal** controls fonts, theme, colors, cursor, scrollback
and shell startup. Apply appearance changes to open tabs; shell arguments and
environment overrides take effect on new or restarted sessions. Jobs remaining
in the terminal's Linux session are stopped on close; programs that deliberately
detach into a different session are outside that cleanup.

## Analysis and settings

libclang colors tokens from the current buffer. It shares the active project's
compilation commands with clangd, including working directories, include paths,
macros and language modes. The language worker queries the compiler driver for
implicit include paths, macros and language settings and caches the result for
each compiler and compilation context. A change to the editor's environment or
the compiler invalidates the probe and refreshes open files, so
analysis matches a real build behind compiler wrappers such as Nix's without
hardcoding any toolchain location. Headers use an observed including source file when
available, then nearby matching sources. Open files are reanalyzed when the
database changes. Use **Compilation Database** in the command palette to
override discovery, or to return to the active build or a workspace database in
the root or `build/`.

clangd handles errors and warnings in a single subprocess with background
indexing off, so it writes no index into your project. Editing and fallback
token coloring work without clangd, a build tool or a database. Token coloring
is skipped above 1 MiB and diagnostics above 2 MiB. **Go to Definition** sees
the symbols visible to the current file: its own code and its includes. A
function declared in a header and defined in another source file resolves to
that declaration unless the defining file is also open.

On Linux, cedit saves preferences to `$XDG_CONFIG_HOME/cedit/settings.json`
and session state to `$XDG_STATE_HOME/cedit/session.json`. The defaults are
`~/.config` and `~/.local/state` respectively. The interface language menu
offers English (US) and Chinese (Simplified); unavailable locales fall back to
`en_US`.

When reopening the last workspace, cedit restores saved-file tabs, their
cursor positions and the active tab from the previous clean exit. Missing
files and unsaved drafts are skipped. Restore is limited to 64 tabs and 64 MiB
of source text, with the active file given priority.
