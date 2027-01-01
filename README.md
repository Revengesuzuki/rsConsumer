<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/banner-light.webp"><img width="100%" src="docs/images/art/banner-dark.webp" alt="rsConsumer. A tin labelled lib. Its ring pull has broken off."></picture>

rsConsumer is for authors of C++ libraries that install a CMake package. It installs your library in a temporary folder, plays the part of the first person who calls `find_package`, and shows what goes wrong for them. It can do the same for people who find it with pkg-config or add your source with `FetchContent` or `add_subdirectory`, and show what the users of your last release would lose with the next one. You do not have to change the library or write a test project.

Try it on Linux or macOS, with the path of your library at the end:

```sh
git clone https://github.com/Revengesuzuki/rsConsumer && cmake -S rsConsumer -B rsConsumer/build &&
  cmake --build rsConsumer/build && rsConsumer/build/rsconsumer check path/to/library
```

For Windows, and for libraries that need options, see [below](#get-it). This is the output for a library with a mistake:

```console
$ rsconsumer check .
NO consumer builds for toy::toy (package toy)

Findings
  [forgotten-dependency] target toy::toy
      links to Threads::Threads, and the package config never finds it. A find_dependency() call is probably missing.
      > CMake Error at <prefix>/lib/cmake/toy/toyTargets.cmake:61 (set_target_properties):
      >   The link interface of target "toy::toy" contains:
      >     Threads::Threads
[...]
1 finding. 1 thing not checked.
```

The library compiled and installed without a warning, and rsConsumer exits with 1. The first person to write `find_package(toy)` gets the error above, because the author's own build had already found Threads and nobody else's has.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/how-light.webp"><img width="100%" src="docs/images/art/how-dark.webp" alt="Three steps. Your library is installed. A small project tries to use it. You see what the next person would run into."></picture>

## What happens to your library

1. The source is copied to a temporary folder, then configured, built and installed there. CMake configures it only once, in an empty build folder. A second run can hide a mistake, because values from the first run are still in the cache.
2. The installed files are moved to another path. The source and build copies are put out of reach.
3. For every package and every target it exports, a small project calls `find_package`, links the target and builds.
4. If one of them fails, it is tried again at the old path, then with the source and build folders back. This separates a broken package from one that only works in its original place.
5. The `#include` lines of the installed headers are followed. When a header asks for a file you have but did not install, the compiler has to confirm it before it is reported.
6. Every object of a static library is linked, which shows symbols that a forgotten private dependency should define. That includes library files that a target only names, by path or with `-L` and `-l`. On Linux every shared library is linked too, so that the linker looks for the libraries it needs. A C library is linked to a C program too, because C++ programs get libm by themselves. Nobody links to an installed program or plugin, so on Linux rsConsumer reads which libraries they need and looks for them where the system does.
7. The headers users start from, at most 25 of them, are compiled with a consumer's flags. If one fails and your own `-D` or `-std` flags fix it, your package forgot to pass them on. The headers of a C library are compiled as C too.

Your source folder is only read. But the CMake files and install scripts of the library run on your machine with your rights, as in any build. Check only code that you would build anyway.

rsConsumer itself starts `cmake`, your compiler and with `--pkg-config` that program, from the full paths in your `PATH` and never from the folder of the library. It installs nothing on your system and opens no network connection. It does not stop the library from doing so, for example with `FetchContent`. Visual Studio's own programs keep a cache in `AppData\Local\Microsoft`, here as in every build with them.

Everything is written to a folder called `rsconsumer-` and some letters in the folder for temporary files. It is removed at the end, also after Ctrl-C. With `--previous` there are two. If the program is killed by force, that folder stays and you can delete it. If the library enters its build folder in CMake's package registry, the entry is removed too. On Windows that is a key of the system's registry, and only entries for that folder are touched.

## Get it

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/install-light.webp"><img align="right" width="110" src="docs/images/art/install-dark.webp" alt=""></picture>

You need CMake 3.20 or newer and a C++20 compiler, on Linux, macOS or Windows. The small projects need a C compiler too. In the folder of the source, from the [latest release](https://github.com/Revengesuzuki/rsConsumer/releases/latest) or a clone:

```sh
cmake -S . -B build
cmake --build build
./build/rsconsumer check path/to/library
```

Visual Studio puts the program in `build/Release` and needs `--config Release` in the second line.

Options for the library go after `--`:

```sh
rsconsumer check path/to/library -- -DTOY_INSTALL=ON -DCMAKE_PREFIX_PATH=/opt/deps
```

`--preset` cannot be passed on, because a preset also chooses the build folder. Give its `cacheVariables` and its `toolchainFile` as `-D` options.

The small projects get the same compiler, toolchain, system, build type and places to look for dependencies, but not the options of the library. An option that your toolchain file mentions, such as the name of a board, reaches them too. A relative place in `CMAKE_PREFIX_PATH` or a `*_DIR` starts in the folder of the library, as in CMake. With `--prefix` it starts in the current folder. If the library installs a dependency too, the small projects get that copy, and not the one that a `*_DIR` or `*_ROOT` in the options, the toolchain file or the environment names.

One build type is checked at a time. It is Release, or what you give as `-DCMAKE_BUILD_TYPE` after `--`, also with generators that keep several in one build folder.

A library that is already installed can be checked where it is. Name the folder above `lib` and `include`. It is not moved, and without the source a missing header cannot be told apart from somebody else's, so this finds less:

```sh
rsconsumer check --prefix /opt/toy --package toy
```

With `--package` the targets of the other packages in that folder are left out. Nothing says whose a header is, so what `--headers` finds is then "not checked", except for headers with the name of the package or in a folder with its name.

If a package is there in two versions, only the one that `find_package` picks is checked. The other one is named under "Not checked", with the option that selects it.

`rsconsumer --help` lists the rest.

To check a static and a shared build in one go, add `--shared-and-static`. It builds the library twice, with `BUILD_SHARED_LIBS` off and on, and reports each build under its own heading.

### When others add your source

Many people never install a library. They write `FetchContent` or `add_subdirectory`, and your `CMakeLists.txt` becomes a part of their project. Then `CMAKE_SOURCE_DIR` is their folder, and your tests may be built with their program. To try that too, add `--subproject`:

```sh
rsconsumer check path/to/library --subproject
```

The source is copied into another project, which links to each of your libraries and includes up to 25 headers of each. If something fails, the same is tried in your library's own build. It is a finding only if it works there. For a library with `include(${CMAKE_SOURCE_DIR}/cmake/more.cmake)` this comes out:

```console
Findings
  [subproject-configure] add_subdirectory
      stops with an error, although the library configures on its own.
      > CMake Error at library/CMakeLists.txt:3 (include):
[...]
      > CMakeLists.txt:3 uses CMAKE_SOURCE_DIR, which is a folder of the other project here. PROJECT_SOURCE_DIR stays with the library.
```

`--subproject-only` leaves out the installed library, for example if yours has no install rules. The libraries that are tried are those with an alias and those that `install(TARGETS)` names. If there are none, it is every library outside of folders such as `tests` and `third_party`.

### When others use pkg-config

Makefiles, Autotools and Meson ask pkg-config for your library. They read `toy.pc` and never see the CMake package, so a mistake there does not show up in any CMake test. To try that file too, add `--pkg-config`:

```sh
rsconsumer check path/to/library --pkg-config
```

pkg-config is asked for the flags of every installed `.pc` file. With these flags, up to 25 of its headers are compiled and a program is linked to the library, with every object of a static one. For a file that puts `${prefix}/` before a full path, and forgets a library, this comes out:

```console
== used with pkg-config ==
NO consumer builds for toy.pc

Findings
  [pc-wrong-path] toy.pc
      names a folder for headers that is not there. No header of the library is found.
      > -I<prefix><prefix>/include
  [pc-undefined-symbols] toy.pc
      A program that uses it lacks zlibCompileFlags, also with --static. With the CMake target toy::toy it builds, and that links to ZLIB::ZLIB.
[...]
```

If a header fails, the same is tried with the flags of the CMake target for that library, or with those of your own build. It is a finding only if it works there.

`--pkg-config-only` leaves out the CMake package, for a library that has none. You need pkg-config or pkgconf, and GCC or Clang. If the variable `PKG_CONFIG` names a program, that one is used. Dependencies are looked for in `PKG_CONFIG_PATH` and `CMAKE_PREFIX_PATH`.

With only a static library, a consumer may need `pkg-config --static`. That is how pkg-config is meant to work, so it is a note. It is a finding if the program does not link with `--static` either.

### Before a new release

Give it the version that people have now, and it shows what breaks for them:

```sh
git worktree add ../toy-1.4 v1.4.0
rsconsumer check . --previous ../toy-1.4
```

Both versions are installed. Everything a consumer could do with the old one is then tried with the new one: `find_package` with the name and the old version, the targets, components, variables and functions of the package, and the `#include` lines. Only what worked before and does not work now is a finding. For a library that renamed a target and a header this comes out:

```console
== compared with the previous version ==
toy: 1.4.0 before, 1.5.0 now
built a consumer for toy::io (package toy)
NO consumer builds for toy::toy (package toy)

Findings
  [lost-target] toy::toy
      was there after find_package(toy) with the previous version, and is not there now. New in this version: toy::core.
  [lost-header] #include <toy/part.h>
      worked for those that link to toy::io with the previous version, and the file is not found now.
      > <toy/part.h> may be <prefix>/include/toy/inner/part.h now
```

After a new major version, or a new minor one if the major version is 0, consumers expect changes. Then the same list appears under "Notes" and the exit code stays 0.

The folder can also be an install of the previous version, the folder above `lib` and `include`, and `--previous` works together with `--prefix`. The options after `--` go to both versions. `--previous-only` leaves out the other checks.

Functions and classes are not compared. If a header is still there and compiles alone, a function that is gone from it is not noticed. [ABI Compliance Checker](https://lvc.github.io/abi-compliance-checker/) and [libabigail](https://sourceware.org/libabigail/) look at those.

`--json result.json` also writes the result as JSON, see [below](#json). A file that is already there is replaced only if rsConsumer wrote it, or if it is empty. Otherwise nothing is checked and the exit code is 2.

## In GitHub Actions

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/action-light.webp"><img align="right" width="110" src="docs/images/art/action-dark.webp" alt=""></picture>

```yaml
- uses: actions/checkout@v5
- uses: Revengesuzuki/rsConsumer@v3.2.0
  with:
    cmake-args: |
      -DTOY_INSTALL=ON
    options: |
      --shared-and-static
```

To compare with the last release, check it out into a folder of its own. Give its name in the options:

```yaml
- uses: actions/checkout@v5
- uses: actions/checkout@v5
  with:
    ref: v1.4.0
    path: previous
- uses: Revengesuzuki/rsConsumer@v3.2.0
  with:
    options: |
      --previous
      previous
```

`cmake-args` and `options` take one argument per line. `path` is the folder of the library, if it is not the top of the repository. Findings appear as annotations on the run and fail the job. Set `fail: false` to only show them. The job still fails if there is no result. Install the library's own dependencies in an earlier step. The outputs `exit-code` and `json` are there for later steps. The action writes only to the runner's folder for temporary files, and `permissions: contents: read` is enough for it.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## What it reports

These make the exit code 1:

| | |
|---|---|
| `forgotten-dependency` | A target links to another target that the package never looks for, or that its config file loads too late |
| `missing-header` | An installed header or module file includes a file that was not installed, or is at another path. Also if the library's own build finds the file in the folder of a dependency, and the package does not pass that folder on |
| `headers-unreachable` | Headers are installed, but linking to the library does not give a folder that has them |
| `no-headers` | No header and no C++20 module was installed, and the source has public headers |
| `documented-header` | Your README tells users to include a header that was not installed, and no CMake file mentions it |
| `config-not-found` | `find_package` does not look where the config file is, or does not accept its name |
| `no-config-file`, `targets-not-included` | The targets are exported, but nothing loads them |
| `find-module-not-installed` | The package needs the project's own `FindX.cmake`, which stayed behind |
| `wrong-include-dir` | A target names an include folder that is not there |
| `library-not-found` | A target, or on Linux a shared library, a program or a plugin, needs a library that is not there or that the linker or the system cannot find |
| `version-refused` | `find_package(toy 1.2.3)` fails, although 1.2.3 is the version of the package. The version file refuses it, has a name that CMake does not look for, is in another folder than the config file, or was not installed |
| `function-broken` | A function or macro of a CMake file uses a file or target that is not there, or looks for its own file in the folder of its caller |
| `package-broken`, `target-broken` | It fails in some other way, with CMake's or the compiler's message. Also if the file of an imported program or plugin is not there, or if the package looks for another one of yours that was not installed or has a slightly different name. The same goes for a file of yours that its `find_library()` or `find_path()` does not find |
| `undefined-symbols` | A static library, or on Linux a shared one, uses functions that nothing in the package defines. Also if a target names static libraries in an order in which GNU's linker does not find them |
| `needs-author-flags` | A header compiles only with a macro from your own build |
| `leaked-path` | An installed CMake or pkg-config file uses the path of your source or build folder, or an `#include` line does |
| `fixed-prefix`, `needs-author-tree` | It works or finds its files only at the old path, or only beside your source and build folders |

With `--subproject` there are these too, and `headers-unreachable` can mean the source:

| | |
|---|---|
| `subproject-configure` | CMake stops with an error if another project adds the source |
| `subproject-target` | A library does not build there, or is not there at all |
| `subproject-header` | A header compiles in your own build, but not for a project that links to the library |
| `subproject-build` | Something else that is built there by default fails, such as an example |

With `--pkg-config` there are these:

| | |
|---|---|
| `pc-broken` | pkg-config refuses the file, or it asks for another file of yours that is not there or has a different name |
| `pc-wrong-folder` | The file is installed where pkg-config does not look |
| `pc-not-filled-in` | `@NAME@`, a generator expression, a list with semicolons or the name of a CMake target is left in the text, or a variable is used that no line sets |
| `pc-version` | The version is missing, or starts with a letter as in `v1.2.3`. Then pkg-config refuses every request such as `toy >= 1.0` |
| `pc-wrong-path` | A folder behind `-I` or `-L` is not there, for example `${prefix}//usr/lib` |
| `pc-header` | A header does not compile with these flags, or no flag leads to the headers |
| `pc-library-not-found` | A library behind `-l` has another name, is in another folder or was not installed, or the installed one is not named |
| `pc-undefined-symbols` | A program that uses the static library does not link. The output names the library that would help, if one is found |

With `--previous` there are these, for what worked with the previous version:

| | |
|---|---|
| `lost-package` | `find_package` does not find the package by its old name |
| `package-breaks` | The package is there, and stops CMake with an error |
| `lost-version` | `find_package(toy 1.4.0)`, with the number of the previous version, is refused. It is a note if the previous version had the same rule, such as `SameMinorVersion` |
| `lost-target`, `target-breaks` | A target is not there, or a program that links to it does not build |
| `lost-header` | An `#include` line does not find its file. It is a note if the file is still there by another path, or did not compile alone before |
| `header-breaks` | A header is there and does not compile alone any more |
| `lost-component` | `find_package(toy COMPONENTS net)` is refused |
| `lost-variable` | A variable such as `TOY_LIBRARIES` or `TOY_INCLUDE_DIRS` is empty. It is a note for variables with other names |
| `lost-function` | A CMake function or macro of the package is not there |
| `lost-pc-file` | A file for pkg-config was not installed |

What looks private is a note, such as a target that others needed only to link, or a function with `internal` in its name. Headers in folders such as `detail` are not looked at.

Use `--allow-fixed-prefix` if your package is not meant to be moved.

If a target fails only because it links to a broken one, the finding is about the broken one and names the other.

Notes never change the exit code. They cover broken headers in folders such as `detail` or `experimental`, full paths to libraries or packages on your machine, packages that yours brings along and finds itself, parts that work only by way of the package that loads them for a component, paths of your source folder in comments, macros, conditions, messages and descriptions, packages that give their include folder only in a variable such as `TOY_INCLUDE_DIR`, packages that need C in the project of a consumer, headers that need a newer C++ standard than the package asks for, or a flag such as `-mavx2` or a precompiled header that only your own build has, the old install path in a CMake file, headers that stop with their own `#error` for everybody but the library, targets in a file that no config file includes, headers that find another header only in the include folder of a target they do not link to, headers below `include` that no target leads to, headers that consumers find only by a name with a version in it, such as `<toy-1.0/toy/toy.h>`, libraries that lack symbols which the library of a component defines, library files that need each other, so that no order is right for the linker, libraries with Fortran in them, which need its runtime libraries, and C++ libraries with a header for C programs, if the package does not say that C++ is in them.

Headers that may have been forgotten are notes too, because some are left out on purpose. You see one when your README, manual or examples include a header that was not installed or that consumers find only by another path, when nearly everything around it was, or when its source file was compiled into the library. A README in a subfolder counts too, if the headers around that one were installed. There is also a note if a subfolder makes a library for consumers and none of the headers in its own `include` folder was installed. The note says if no CMake file mentions the header.

A package can define no targets and only variables, such as `TOY_LIBRARIES` and `TOY_INCLUDE_DIRS`. Then the small projects use those, and the output calls them by the name of the first one.

A program with `ENABLE_EXPORTS` that installs headers counts as a target too. A small plugin is linked to it.

Under "Not checked" you find what could not be tried here, for example a header that needs a library you do not have, or a target that the package loads only for a component or in a function that you have to call. The same goes for a target whose dependency the package looks for only then. `--components` names components to ask for. A package that has no components is asked without them, and a name that the package refuses is "not checked", not a finding. Like a plain `cmake --install`, the check leaves out components with `EXCLUDE_FROM_ALL`. If something is wrong, their names are listed too, because a missing file may belong to one of them.

Exit code 0 means nothing was found in the targets that were tried. Exit code 2 means there is no result: the library did not build, it installed nothing, or no target could be tried.

`--headers` also compiles every public header alone, and reports `header-not-standalone` for those that fail, unless `needs-author-flags` has already named the macro or the standard that they lack. It is off because many good libraries have headers that are not meant to be used that way.

These names appear only under "Notes" or "Not checked". Some of the names above appear there too, if the case is less certain:

| Notes | |
|---|---|
| `left-behind` | A header that was not installed, and most others around it were |
| `machine-path` | A full path to a library or package outside of yours |
| `nested-prefix` | A config file in a prefix of its own, which consumers have to add |
| `same-build` | `BUILD_SHARED_LIBS` made no difference |
| `needs-language` | The package works only if the project enables C, and not with `project(app LANGUAGES CXX)` |
| `second-find-package` | `find_package(toy)` works once and fails the second time in the same project. That happens if two parts of a project, or a project and another library, ask for the package |
| `changes-consumer` | `find_package(toy)`, or the source with `--subproject`, changes settings of the whole project, such as `CMAKE_CXX_FLAGS` or `CMAKE_CXX_STANDARD`, or replaces `CMAKE_MODULE_PATH` |
| `other-name` | The target is `toy::toy` after `find_package`, and only `toy` in a project that adds the source |
| `builds-extras` | Tests or examples are built in every project that adds the source |
| `common-target-name` | A target with a name such as `uninstall` or `docs`. Two of them in one project are an error in CMake |
| `new-major-version` | What is lost is only a note, because of the step in the version |
| `accepts-old-version` | The version file accepts requests for the previous version after such a step, although something is lost |
| `new-dependency` | The package looks for another package, and did not before |
| `newer-standard` | A target asks its consumers for a newer C++ standard than before |
| `pc-needs-static` | Only a static library is installed, and a program links only with `pkg-config --static` |
| `pc-fixed-prefix` | The `.pc` file gives the old folder after the library was moved, also with `pkg-config --define-prefix`. Not with `--allow-fixed-prefix` |
| `pc-version` | The `.pc` file and `project()` have different versions |
| `writes-to-consumer` | The library writes a file to the source folder of the project that adds it |

| Not checked | |
|---|---|
| `needs-components`, `component-not-found` | A component has to be named, or the package refuses the one you named |
| `targets-not-loaded`, `no-targets` | Targets in the installed files that `find_package` did not give, or no library at all |
| `component-not-installed` | A component that a plain `cmake --install` leaves out |
| `dependency-not-here`, `external-header` | A package or header of somebody else, or a compiler for a language that the package enables, is not on this machine, or only a target that was not tried may lead to that header |
| `config-file` | A helper of another package, or one of two versions |
| `headers` | No installed header could be tried |
| `pc-odd-option` | The `.pc` file gives consumers an option such as `-o` or `-fplugin`, which can write files or start programs. rsConsumer does not pass it on |
| `previous-version` | A package or target that did not work with the previous version either |

## JSON

| Field | |
|---|---|
| `rsconsumer`, `format` | Version of the program, and of this layout, now 1. A new field does not change `format` |
| `exit_code` | As above |
| `builds` | One entry, or more with `--shared-and-static`, `--pkg-config`, `--previous` and `--subproject`. The rest of the table is about an entry |
| `build` | `default`, `static` or `shared`. With `--pkg-config`, `--previous` or `--subproject` it is `installed` in place of `default`, and there is one more entry for each, `pkg-config`, `comparison` and `subproject` |
| `versions` | With `--previous`, a text such as `toy: 1.4.0 before, 1.5.0 now` for each package. Else empty |
| `no_result_because` | The reason if the check stopped, else `null` |
| `usable_targets`, `unusable_targets` | Targets for which a consumer builds or does not. A package that does not load is in the second list. With `--pkg-config` these are the `.pc` files |
| `headers_followed` | Number of installed headers whose `#include` lines were followed |
| `results` | A list. `level` is `finding`, `note` or `not-checked`, `kind` is the name in brackets in the normal output, and `subject`, `message` and `evidence` hold its text |

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## Tried on real projects

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/measured-light.webp"><img align="right" width="110" src="docs/images/art/measured-dark.webp" alt=""></picture>

Seven random samples of C++ projects were checked on Linux with GCC 13. The first three come from one public list, the next two from the ports of vcpkg, without the projects of the first list. The last two were drawn from both together, so some of their projects were in earlier samples too. Compiler optimization was off to save time, and tests and examples were off in the first, sixth and seventh sample. In the last two, options with INSTALL in their name were turned on.

| | First | Second | Third | Fourth | Fifth | Sixth | Seventh |
|---|---|---|---|---|---|---|---|
| Projects | 90 | 100 | 100 | 120 | 80 | 388 | 164 |
| Gave a result | 72 | 67 | 59 | 67 | 47 | 215 | 77 |
| With findings (exit code 1) | 8 | 9 | 5 | 11 | 12 | 29 | 8 |

The others did not configure, build or install here, ran out of time, or needed a dependency that was missing. The findings of all 82 projects were looked at by hand and the problem was real in each one. In 64 of them a separate consumer, which rsConsumer did not write, failed as well.

The first five samples showed four false alarms, and in two more projects a wrong finding stood next to real ones. The rules were changed each time and the table is from after that. The last two samples showed none. The table was made with version 0.3.0, always with a Release build.

Version 0.3.1 fixes false alarms that the samples could not show, for example with `-DCMAKE_BUILD_TYPE=Debug`. It was compared with 0.3.0 on 36 well-known libraries. The output was the same for 34 of them. In the other two, a note about a header that has an installed namesake is gone. Ten of these libraries were also checked as Debug builds: 0.3.0 had wrong findings for all ten, 0.3.1 has one finding, and that one is real. Version 0.3.2 gave the same output as 0.3.1 in all 46 of these runs. Versions 0.3.3 to 3.1.0 were tried on about 2350 small packages written for that purpose.

`--pkg-config` was also tried on 34 well-known open source libraries with 55 `.pc` files, on Linux with GCC 13. It reported no finding. A separate script linked programs with the flags for 26 of them and agreed, also about the 8 notes on static libraries. Then one known fault was put into each of seven libraries, for example a wrong include folder or a missing `Requires`, and all seven were found. This says little about small or unusual projects, or about macOS and Windows.

Nobody has measured how often the findings of `--previous`, `--subproject`, `version-refused`, `function-broken`, `needs-language`, `changes-consumer` and `second-find-package`, and the checks of programs and plugins, are wrong on real packages. Still, expect an occasional false alarm on a project with an unusual layout.

### Systems

| System | What was run |
|---|---|
| Linux, GCC 13, GCC 14 and Clang 18, CMake 3.20, 3.28 and 4.5 | The tests, and the samples above with GCC 13 and CMake 3.28 or 3.31 |
| macOS 15, Apple Clang 17 | The tests |
| Windows Server 2025, Visual Studio 2026 (MSVC 19.52) | The tests with Ninja, but not those of `--pkg-config`. 33 of them also with Visual Studio's own project files |
| Windows Server 2025, MinGW GCC 15 | 189 of the tests with Ninja, one healthy library with Makefiles |

The GitHub Action was run on `ubuntu-24.04`, `macos-15` and `windows-2025`, on a healthy library and on one without its header. The repository [rsConsumer-example](https://github.com/Revengesuzuki/rsConsumer-example) does the same from outside, with the lines from above.

### What it misses

Known faults were put into the installed files of the 69 healthy projects of the seventh sample, one at a time, by a separate script. No rule was written for these projects, except one: the config file that does not load the targets was first found in 46 of 55, and the rule was improved after that.

| Fault | Reported as a finding |
|---|---|
| Config file moved to a folder CMake does not search | 69 of 69 |
| Config file not installed | 54 of 54 |
| Include folder in the author's source tree | 44 of 44 |
| The only header not installed | 18 of 18 |
| Include folder points to a missing folder | 68 of 69 |
| Package tied to its original path | 68 of 69 |
| Config file does not load the targets | 54 of 55 |
| A header that another header includes not installed | 45 of 46 |
| Library file not installed | 37 of 39 |
| Include folder dropped from the targets | 64 of 68 |
| `find_dependency` calls removed | 12 of 16 |
| Private library dropped from a static target | 2 of 3 |
| A header that no other header includes not installed | 9 of 49, and a note in 35 more |
| A whole folder of such headers not installed | 0 of 9, and a note in 8 more |

In the last two rows and in the row about the only header, the script also removed the name of the header from the CMake files, as if the author had never listed it. Version 0.2.0 said nothing at all about 8 of the 18, 13 of the 49 and 5 of the 9. Now it is none, 5 and 1.

Some of the misses are harmless, for example a removed `find_dependency` that no target needed, or a targets file that the config file does not use.

Dropping a compile feature or a macro from the package was tried 43 times and never reported as a finding. In most of these projects the compiler's default was enough and nothing broke, but this was not checked one by one.

## Other tools

If you can add a check to your own CMake files, look at KDE's [ECMInstalledLibraryCheck](https://api.kde.org/ecm/module/ECMInstalledLibraryCheck.html) first. You list the public headers, and it builds a consumer with one source file for each. It can also test version macros and compile definitions, which rsConsumer does not. Its manual says nothing about moving the installed files, so it can miss a path that still exists on your machine.

For a new release, [ABI Compliance Checker](https://lvc.github.io/abi-compliance-checker/) and [libabigail](https://sourceware.org/libabigail/) compare the functions and types of two versions. I found no tool that compares two versions of a CMake package.

I found no tool that adds the source of a library to another project and says what breaks. Some libraries have a test project of their own for it, and if yours does, you need `--subproject` less.

CMake's own [VERIFY_INTERFACE_HEADER_SETS](https://cmake.org/cmake/help/latest/prop_tgt/VERIFY_INTERFACE_HEADER_SETS.html) compiles each header in your header sets alone. It works in the build folder and looks at no installed file.

For files of pkg-config there is `pccritic`, which comes with pkgconf 3. It reads the text and gives it a grade. Its manual says nothing about building a program. I found no tool that does that with the installed files of a library.

## Limits

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/limits-light.webp"><img align="right" width="110" src="docs/images/art/limits-dark.webp" alt=""></picture>

- Headers are checked with GCC, Clang and Visual Studio's compiler, and with the Makefiles, Ninja, Ninja Multi-Config and Visual Studio generators. `-G` accepts no other generator. NMake and clang-cl have not been tried.
- Only the folder you name is copied. A library that needs files from outside of it does not build here, and there is no result. That goes for a `CMakeLists.txt` in a folder such as `build/cmake`, which reads the files above it, and for a symbolic link. Such a library can be installed first and checked with `--prefix`.
- No small project imports a C++20 module. CMake compiles the module files of a target that exports them in a `FILE_SET`. Of other installed module files, only the `#include` lines are followed. A module file that was left out of the install is not noticed.
- The symbols of a static library are checked only if the linker can read all of its objects. It cannot, for example, if Clang built it with link-time optimization and GNU's linker is used. That is reported as not checked.
- What a shared library needs is checked only on Linux with GNU's linker. The other linkers that were tried, lld and gold, say nothing if a library is missing. Programs and plugins are looked at on Linux with every linker. A library of yours in `lib` counts as found by them, because the system looks there if the prefix is `/usr`. Nothing is said about them either if the library is installed and one of the installed files mentions `LD_LIBRARY_PATH`, or if the option `--package` is used.
- If the headers of a dependency are in a folder that the compiler searches by itself, such as `/usr/include`, every consumer here finds them. A dependency that should be `PUBLIC` is then not noticed.
- A header is fine here if one of the targets makes it work. If two targets share an include folder, and only one of them passes a dependency on that both need, the mistake in the other is not noticed.
- The headers inside of a macOS framework are not followed, so a header that is missing there is not noticed.
- Nothing is run. A library that builds and links but behaves differently for consumers looks fine here. That goes for installed programs and plugins too, and for functions and macros of the package. rsConsumer only reads them, and sees a file or target of yours that they name and that is not there.
- `--pkg-config` does not work with Visual Studio's compiler, with `PKG_CONFIG_SYSROOT_DIR`, if the path of the temporary folder or of `--prefix` has a space in it, or for a second build with `--shared-and-static`: it uses the options after `--` as they are. What a shared library needs is left to the check of the CMake package. If several `.pc` files are installed and no CMake target has the same library, a header that fails is left out, because nothing says whose it is. If a header needs a newer C++ standard, that is a note.
- `--pkg-config` with `--prefix` misses more, because other packages may be in that folder. Headers that do not have the name of the `.pc` file in their path are not tried, and that is reported as not checked. A wrong library name is a finding only if the installed library has the name of the `.pc` file. Otherwise it is reported as not checked.
- `--previous` compiles at most 25 headers of a target to see if they still work, those near the top first. It looks for the files of all of them. A CMake file that consumers `include()` themselves is not compared.
- Library files that a target names are not looked at with Visual Studio, or if they are named only in `INTERFACE_LINK_OPTIONS`. With `--prefix` the name of the file has to contain the name of the package.
- The small projects are written in C++, and for a C library one of them in C. Headers of a C library that are no C++ are compiled as C. CMake tells Visual Studio's compiler that the headers of an installed package are external, and then it accepts a few mistakes, such as a missing type in some places. Consumers get no error there, and rsConsumer does not report one. Fortran module files are not checked.
- The dependencies of your library have to be installed. A dependency that is missing on this machine, or here only in a wrong version, is reported as not checked.
- CMake cannot work in a folder with one of the characters `[ ] ; " $ \ | < >` in its path. If the temporary folder or the folder after `--prefix` is one, there is no result.
- Nothing is installed if one of CMake's install rules writes outside of the install prefix, by its `DESTINATION`, its `RENAME` or through a symbolic link that is installed too, or if `install(CODE)` or `install(SCRIPT)` changes `CMAKE_INSTALL_PREFIX` or `ENV{DESTDIR}`. There is no result then. What else such a script does is not inspected. It can still write anywhere, also by changing these two through a name that is only known while it runs. What a project installs while it is built, as `ExternalProject` does, is not looked at either.
- `--subproject` adds the source once, with your default for `BUILD_SHARED_LIBS` and with `BUILD_TESTING` off. The other project enables C and C++ and uses `add_subdirectory`, which `FetchContent_MakeAvailable` calls too, so nothing is downloaded. Two versions of your library in one project, install rules that end up in the other project, and warnings from your headers are not looked at. A header that fails in your own build too is left out without a message, unless all of them fail. A macro that only your `target_compile_definitions(... PRIVATE)` sets is therefore not noticed there. The check of the installed library notices it.
- A file that `-include` or `/FI` names without its folder is looked for at the top of the build folder and in the include folders of that command. If it is somewhere else, a header that needs it is not reported, unless you use `--headers`.
- If a project of yours builds the library with `ExternalProject`, the flags and include folders of that build are read too. They are not with `BUILD_IN_SOURCE`, or if CMake did not make the build. Then a macro or a dependency that the library forgets to pass on is not noticed.

## License

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/license-light.webp"><img align="right" width="110" src="docs/images/art/license-dark.webp" alt=""></picture>

GPL-3.0-or-later, Copyright (C) 2026 Revengesuzuki. Keep the [NOTICE](NOTICE) file in copies and changed versions.
