# Changes

## 0.2.0

- `--shared-and-static` checks both kinds of build in one run.
- `--json` writes the result as JSON, and `--annotations` prints GitHub annotations.
- A GitHub Action that builds and runs the tool.
- New findings: `undefined-symbols` and `needs-author-flags`. New notes: `documented-header` and `left-behind`.
- A config file that adds folders of the old prefix is reported as `fixed-prefix`.
- A config file that forgets its targets is now found when another package in the same prefix works.

## 0.1.0 (not released)

- `rsconsumer check` installs a CMake library in a temporary folder, moves it, and builds a consumer for every exported target.
- Finds forgotten dependencies, headers that were not installed, leaked source and build paths, unreachable config files and packages that break when moved.
- `--prefix` checks an existing install.
- `--headers` compiles every public header alone. Off by default.
