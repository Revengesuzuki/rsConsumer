# rsConsumer

Your library builds and installs. Can anyone else use it?

```console
$ rsconsumer check .
NO consumer builds for toy::toy (package toy)

Findings
  [forgotten-dependency] target toy::toy
      links to Threads::Threads, and the package config never finds it. A find_dependency() call is probably missing.
      > CMake Error at <prefix>/lib/cmake/toy/toyTargets.cmake:61 (set_target_properties):
      >   The link interface of target "toy::toy" contains:
      >     Threads::Threads
```

That library compiled and installed without a warning. The first person to write `find_package(toy)` gets the error above, because the author's own build had already found Threads and nobody else's has.

rsConsumer is a command line tool for C++ libraries that install a CMake package. It installs the library in a temporary folder, plays the part of that first person, and exits with 1 if something is wrong. You do not have to change the library or write a test project.

## What happens to your library

1. The source is copied to a temporary folder, then configured, built and installed there. CMake configures it only once, in an empty build folder. A second run can hide a mistake, because values from the first run are still in the cache.
2. The installed files are moved to another path. The source and build copies are put out of reach.
3. For every package and every target it exports, a small project calls `find_package`, links the target and builds.
4. If one of them fails, it is tried again at the old path, then with the source and build folders back. This separates a broken package from one that only works in its original place.
5. The `#include` lines of the installed headers are followed. When a header asks for a file you have but did not install, the compiler has to confirm it before it is reported.
6. Every object of a static library is linked, which shows symbols that a forgotten private dependency should define.
7. The headers users start from are compiled with a consumer's flags. If one fails and your own `-D` or `-std` flags fix it, your package forgot to pass them on.

Your source folder is only read. Building a project runs whatever its CMake files and install scripts contain, so check only code you would build anyway.

## Get it

You need CMake 3.20 or newer and a C++20 compiler, on Linux, macOS or Windows.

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

A library that is already installed can be checked where it is. It is not moved, and without the source a missing header cannot be told apart from somebody else's, so this finds less:

```sh
rsconsumer check --prefix /opt/toy --package toy
```

`rsconsumer --help` lists the rest.

To check a static and a shared build in one go, add `--shared-and-static`. It builds the library twice, with `BUILD_SHARED_LIBS` off and on, and reports each build under its own heading.

`--json result.json` also writes the result as JSON. The `format` field changes when the layout does.

## In GitHub Actions

```yaml
- uses: actions/checkout@v5
- uses: Revengesuzuki/rsConsumer@v0.2.0
  with:
    cmake-args: |
      -DTOY_INSTALL=ON
    options: |
      --shared-and-static
```

Both inputs take one argument per line. Findings appear as annotations on the run and fail the job. Set `fail: false` to only show them. Install the library's own dependencies in an earlier step. The outputs `exit-code` and `json` are there for later steps.

## What it reports

These make the exit code 1:

| | |
|---|---|
| `forgotten-dependency` | A target links to another target that the package never looks for |
| `missing-header` | An installed header includes a file that was not installed, or is at another path |
| `headers-unreachable` | Headers are installed, but linking to the library does not give their folder |
| `no-headers` | Nothing that looks like a header was installed, and the source has public ones |
| `documented-header` | Your README tells users to include a header that was not installed, and no CMake file mentions it |
| `config-not-found` | `find_package` does not look where the config file is, or does not accept its name |
| `no-config-file`, `targets-not-included` | The targets are exported, but nothing loads them |
| `find-module-not-installed` | The package needs the project's own `FindX.cmake`, which stayed behind |
| `wrong-include-dir`, `library-not-found` | A target names a folder or library that is not there |
| `package-broken`, `target-broken` | It fails in some other way, with CMake's or the compiler's message |
| `undefined-symbols` | A static library uses functions that nothing in the package defines |
| `needs-author-flags` | A header compiles only with a macro from your own build |
| `leaked-path` | An installed file contains the path of your source or build folder |
| `fixed-prefix`, `needs-author-tree` | It works or finds its files only at the old path, or only beside your source and build folders |

Use `--allow-fixed-prefix` if your package is not meant to be moved.

Notes never change the exit code. They cover broken headers in folders such as `detail` or `experimental`, full paths to libraries on your machine, headers that your README or examples include but that belong to an option or are only used in examples, headers that were left out while most of their folder was installed or while their source file was compiled, and headers that need a newer C++ standard than the package asks for. Under "Not checked" you find what could not be tried here, for example a header that needs a library you do not have.

Exit code 0 means nothing was found in the targets that were tried. Exit code 2 means there is no result: the library did not build, it installed nothing, or no target could be tried.

`--headers` also compiles every public header alone. It is off because many good libraries have headers that are not meant to be used that way.

## Tried on real projects

Five random samples of C++ projects were checked on Linux with GCC 13. The first three come from one public list, the last two from the ports of vcpkg, without the projects of the first list. Compiler optimization was off to save time, and tests and examples were off in the first sample.

| | First | Second | Third | Fourth | Fifth |
|---|---|---|---|---|---|
| Projects | 90 | 100 | 100 | 120 | 80 |
| Gave a result | 72 | 67 | 59 | 67 | 47 |
| With findings (exit code 1) | 8 | 9 | 5 | 11 | 12 |

The others did not configure, build or install here, ran out of time, or needed a dependency that was missing. All 45 projects with findings were looked at by hand and the problem was real in each one. Thirty-two were also built with a separate hand-written consumer.

The second sample first showed one false alarm, the third two, the fourth none and the fifth one, a broken header that was private. In two more projects of the last samples a wrong finding stood next to real ones. The rules were changed each time and the table is from after that, so expect an occasional false alarm on a project with an unusual layout.

### Systems

| System | What was run |
|---|---|
| Linux, GCC 13 and Clang 18, CMake 3.20, 3.28 and 4.2 | The tests, and the samples above with GCC 13 and CMake 3.28 or 3.31 |
| macOS 15, Apple Clang 17 | The tests |
| Windows Server 2025, MinGW GCC 15, Ninja and MinGW Makefiles | The tests with Ninja, one healthy library with Makefiles |
| Windows Server 2025, Visual Studio 2026 | One healthy library, static and shared |

The GitHub Action has only been run on `ubuntu-24.04`.

### What it misses

Known faults were put into the installed files of 48 healthy projects of the first three samples, one at a time, by a separate script.

| Fault | Reported as a finding |
|---|---|
| Include folder points to a missing folder | 48 of 48 |
| Package tied to its original path | 48 of 48 |
| Config file moved to a folder CMake does not search | 48 of 48 |
| Config file not installed | 41 of 41 |
| A header that another header includes not installed | 31 of 31 |
| Include folder in the author's source tree | 27 of 27 |
| Library file not installed | 17 of 17 |
| Include folder dropped from the targets | 47 of 48 |
| Config file does not load the targets | 38 of 39 |
| `find_dependency` calls removed | 9 of 10 |
| Private library dropped from a static target | 2 of 3 |

The hardest fault is a forgotten header that no other header includes. It was tried again with the current rules on 77 healthy projects of the fourth and fifth samples:

| Fault | Reported as a finding |
|---|---|
| The only header not installed | 27 of 28 |
| One of several headers not installed | 2 of 49, and a note in 36 more |

The last row is the weak spot. A missing header like that is a finding only when your README tells users to include it and no CMake file mentions it. It is a note when your examples use it, when most of its folder was installed, or when its source file was compiled into the library. Some of the misses are harmless, for example a removed `find_dependency` that no target needed.

Dropping a compile feature or a macro from the package was tried 29 times and never reported. In most of these projects the compiler's default was enough and nothing broke, but this was not checked one by one.

## Other tools

If you can add a check to your own CMake files, look at KDE's [ECMInstalledLibraryCheck](https://api.kde.org/ecm/module/ECMInstalledLibraryCheck.html) first. You list the public headers, and it builds a consumer with one source file for each. It can also test version macros and compile definitions, which rsConsumer does not. It does not move the prefix, so it can miss a path that still exists on your machine.

CMake's own [VERIFY_INTERFACE_HEADER_SETS](https://cmake.org/cmake/help/latest/prop_tgt/VERIFY_INTERFACE_HEADER_SETS.html) compiles the headers in your header sets alone, before anything is installed.

## Limits

- Headers are only checked with GCC or Clang and the Makefiles or Ninja generator. Steps 5 and 7 are left out with Visual Studio and reported as not checked.
- Nothing is run. A library that builds and links but behaves differently for consumers looks fine here.
- The dependencies of your library have to be installed. A dependency that is missing on this machine is reported as not checked.
- The install step is refused if one of CMake's install rules writes outside the temporary folder. Custom install scripts are not inspected.

## License

GPL-3.0-or-later, Copyright (C) 2026 Revengesuzuki. Keep the [NOTICE](NOTICE) file in copies and changed versions.
