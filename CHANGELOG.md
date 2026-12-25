# Changes

## 0.1.0 (not released)

- `rsconsumer check` installs a CMake library in a temporary folder, moves it, and builds a consumer for every exported target.
- Finds forgotten dependencies, headers that were not installed, leaked source and build paths, unreachable config files and packages that break when moved.
- `--prefix` checks an existing install.
- `--headers` compiles every public header alone. Off by default.
- Linux only.
