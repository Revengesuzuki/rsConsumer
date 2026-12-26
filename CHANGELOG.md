# Changes

## 0.3.4

- No false `needs-author-flags` for a header that stops with its own `#error` for everybody but the library. It is a note, unless the message names the macro.
- A package that cannot be loaded was "not checked" if the word "component" was in its path or its name. It is `package-broken`.
- The same if the package also looks for an optional package that is not here. The optional one got the blame.
- A note, `targets-not-included`, for targets in a file that no config file includes. Before, the output said that components may be needed.
- `--headers` with Clang: a header with its own `#error` was a finding, and is "not checked" now, as with GCC.
- The README describes the JSON file.

## 0.3.3

False alarms that are gone:

- `--components` with a name that the package refuses was `package-broken`. It is reported as not checked. An error inside of a component is still a finding.
- `--components` in a prefix or project with a second package that has no components: that package was `package-broken`. It is asked without them now.
- `target-broken` with a configuration of your own, such as `-DCMAKE_CONFIGURATION_TYPES=Profile`, and `wrong-include-dir` if the include folder has the name of the configuration.
- `package-broken` or `target-broken` if the path of the temporary folder has a character that CMake cannot handle, such as `[`. There is no result now, and the message says why.
- A `machine-path` note, and headers that were not checked, if the installed files name the prefix by a symbolic link.

Also fixed:

- On Windows the program stopped at once if a path had letters outside of ASCII, for example `ğ` in the name of the user. With MinGW, its assembler still needs letters that belong to the language of Windows.
- With several configurations in one build folder, `needs-author-flags` could name the macro of another configuration, and `missing-header` a file from its folder.
- With CMake 3.20 and Ninja, a generated header that was not installed and is included as `<name.h>` was reported as not checked. It is a `missing-header` finding.
- `--prefix` did not say that a second version of a package in the prefix was not checked.
- `--json` twice wrote only the last file. In the action, that left the output `json` without a file.

New: `-G "Ninja Multi-Config"`.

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
