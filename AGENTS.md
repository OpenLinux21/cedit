# Working on cedit

- Base feature work on `develop`, verify there, and commit related changes together. `main` is the integration baseline.
- Configure and build with `cmake -S . -B build -G Ninja` and `cmake --build build`. Run `ctest --test-dir build --output-on-failure` when tests are present.
- Keep FLTK widgets and buffer updates in the UI modules. Use document snapshots for background work; apply results only to the matching live document and revision.
- Preserve existing UTF-8, BOM, and line-ending behavior when changing document I/O.
- For UI changes, verify the affected flow with the keyboard as well as the pointer.
