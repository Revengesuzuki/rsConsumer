# Changes

## 0.3.2

- Faster: CMake examines the compiler once for all small projects of a check, and no longer once for each. On Linux a small library takes about half the time.
- `missing-header` also follows the `#include` lines of installed C++20 module files.
- `package-broken` if the config file asks for another version of a dependency than the one the library was built with. 0.3.1 reported this as not checked.
- No false `undefined-symbols` with `--coverage`, `-fopenmp` or `-fprofile-...` in the compiler flags, or with a flag in `CMAKE_CXX_FLAGS_RELEASE` and the like.
- If not even an empty project configures, for example without a C compiler, there is no result. Before, the package got the blame.
- `--prefix` says so if no target names an include folder and the headers were not looked at.

## 0.3.1

False alarms that are gone:

- With `-DCMAKE_BUILD_TYPE=Debug`, or if the project sets another build type than Release itself, files were left out of the install and healthy packages were reported as broken.
- A toolchain file with a relative path was not found by the consumers. `-D NAME=value` in two words, `--toolchain`, `-A` and `-T` now reach them too, and so do sanitizer flags and `-stdlib`.
- `leaked-path` for a path in a comment behind a command, in a block comment, or in a macro. These are notes.
- `undefined-symbols` for a library that is split on purpose, if the outer part links to the inner one with `PRIVATE`.
- `no-headers` for libraries that install C++20 modules.
- `headers-unreachable` if the package sets `TOY_INCLUDE_DIR` in capitals. This is a note now, and the headers are checked with that folder. Before, a package with `toy_INCLUDE_DIR` was accepted without a word and without looking at its headers.
- A dependency that is here in the wrong version is reported as not checked, like one that is missing.
- `documented-header` could name another file than the one the README means.

Problems that were missed:

- `missing-header` after a line such as `#include <vector> // see src/*.h`, in the first line of a file with a byte order mark, and if a folder has the name of the header.
- `needs-author-flags` for macros of a library written in C.

Also fixed: install code with `$ENV{DESTDIR}` was refused, and `rsconsumer check . | head` could leave the temporary folder behind.

## 0.3.0

- The headers are now checked with Visual Studio's compiler too, with Ninja and with Visual Studio's own project files.
- Forgotten headers that no other header includes are mentioned more often: also when a whole folder was left out, when the manual asks for them, and when CMake writes them. The note says if no CMake file mentions the header.
- `no-headers` also covers libraries whose headers are not in a folder such as `include`.
- `targets-not-included` looks at what the config file can include, not only at its text.
- Several headers that belong to options are one note instead of one each.
- The action was run on Windows and macOS.

## 0.2.0

- `--shared-and-static` checks both kinds of build in one run.
- `--json` writes the result as JSON, and `--annotations` prints GitHub annotations.
- A GitHub Action that builds and runs the tool.
- macOS and Windows, with Apple Clang, MinGW and Visual Studio. With Visual Studio the headers are not checked.
- New findings: `undefined-symbols`, `needs-author-flags`, `no-headers` and `documented-header`. New note: `left-behind`.
- A path of the build folder in a part of the config file that `find_package` skips is only a note.
- A package whose targets need a target nobody looks for is reported as `forgotten-dependency`, with its name.
- Headers named like `foo_internal.h` or `foo_p.h` count as private.
- A config file that adds folders of the old prefix is reported as `fixed-prefix`.
- A config file that forgets its targets is now found when another package in the same prefix works.

## 0.1.0 (not released)

- `rsconsumer check` installs a CMake library in a temporary folder, moves it, and builds a consumer for every exported target.
- Finds forgotten dependencies, headers that were not installed, leaked source and build paths, unreachable config files and packages that break when moved.
- `--prefix` checks an existing install.
- `--headers` compiles every public header alone. Off by default.
