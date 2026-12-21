# Working on cedit

- Base feature work on `develop`, verify there, and commit related changes together. `main` is the integration baseline.
- Configure and build with `cmake -S . -B build -G Ninja` and `cmake --build build`. Run `ctest --test-dir build --output-on-failure`; clangd, GNU Make, Bear and GDB on `PATH` enable their integration tests.
- Keep FLTK widgets and buffer updates in the UI modules. Use document snapshots for background work; apply results only to the matching live document and revision.
- Language changes enter through `src/language/language.hpp`. libclang owns token coloring; clangd owns project-aware diagnostics. Share compilation commands through the language worker.
- Put build-system protocols behind `src/project/build_adapter.hpp` and GDB/MI inside `src/debug/`. Discover tools, run tasks and load project metadata off the UI thread.
- Register user actions and default shortcuts in `src/app/commands.cpp` and dispatch them through `App::command` so menu, keyboard and palette use the same path. Keep command IDs stable for saved bindings.
- Translate static UI text with `tr` and interpolated sentences with `message`. Register locales and catalogs in `src/i18n/i18n.cpp`; English source strings are the fallback.
- Persist user preferences and session state through `Settings`. Keep their XDG locations distinct.
- Preserve existing UTF-8, BOM, and line-ending behavior when changing document I/O.
- For UI changes, verify the affected flow with the keyboard as well as the pointer.
