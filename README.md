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

Your source folder is only read. Building a project runs whatever its CMake files and install scripts contain, so check only code you would build anyway.

## Get it

There is no release yet. You need Linux, CMake 3.20 or newer and a C++20 compiler.

```sh
cmake -S . -B build
cmake --build build
./build/rsconsumer check path/to/library
```

Options for the library go after `--`:

```sh
rsconsumer check path/to/library -- -DTOY_INSTALL=ON -DCMAKE_PREFIX_PATH=/opt/deps
```

A library that is already installed can be checked where it is. It is not moved, and without the source a missing header cannot be told apart from somebody else's, so this finds less:

```sh
rsconsumer check --prefix /opt/toy --package toy
```

`rsconsumer --help` lists the rest.

## What it reports

These make the exit code 1:

| | |
|---|---|
| `forgotten-dependency` | A target links to another target that the package never looks for |
| `missing-header` | An installed header includes a file that was not installed, or is at another path |
| `headers-unreachable` | Headers are installed, but linking to the library does not give their folder |
| `config-not-found` | `find_package` does not look where the config file is, or does not accept its name |
| `no-config-file`, `targets-not-included` | The targets are exported, but nothing loads them |
| `find-module-not-installed` | The package needs the project's own `FindX.cmake`, which stayed behind |
| `wrong-include-dir`, `library-not-found` | A target names a folder or library that is not there |
| `package-broken`, `target-broken` | It fails in some other way, with CMake's or the compiler's message |
| `leaked-path` | An installed file contains the path of your source or build folder |
| `fixed-prefix`, `needs-author-tree` | It works only at the old path, or only beside your source and build folders |

Use `--allow-fixed-prefix` if your package is not meant to be moved.

Notes never change the exit code. They cover broken headers in folders such as `detail` or `experimental`, and full paths to libraries on your machine. Under "Not checked" you find what could not be tried here, for example a header that needs a library you do not have.

Exit code 0 means nothing was found in the targets that were tried. Exit code 2 means there is no result: the library did not build, it installed nothing, or no target could be tried.

`--headers` also compiles every public header alone. It is off because many good libraries have headers that are not meant to be used that way.

## Tried on real projects

Two random samples of C++ projects were taken from a public list and checked on Linux with GCC 13. Compiler optimization was off to save time, and tests and examples were off in the first sample.

| | First sample | Second sample |
|---|---|---|
| Projects | 90 | 100 |
| Gave a result | 72 | 67 |
| Findings (exit code 1) | 7 | 9 |

Of the other 51, 29 did not configure here, 16 did not build or ran out of time, 5 installed nothing and 1 needed a missing dependency. All 16 projects with findings were looked at by hand. In each one the problem was real, and ten were built again with a separate hand-written consumer that failed too.

The first sample was used to design the tool. The second one was new to it, and it showed one false alarm (a header named after the third-party library it adapts) and two kinds of problem the tool did not report as findings yet. The numbers above are from after those fixes. Nobody has measured how many problems it still misses.

## Other tools

If you can add a check to your own CMake files, look at KDE's [ECMInstalledLibraryCheck](https://api.kde.org/ecm/module/ECMInstalledLibraryCheck.html) first. You list the public headers, and it builds a consumer with one source file for each. It can also test version macros and compile definitions, which rsConsumer does not. It does not move the prefix, so it can miss a path that still exists on your machine.

CMake's own [VERIFY_INTERFACE_HEADER_SETS](https://cmake.org/cmake/help/latest/prop_tgt/VERIFY_INTERFACE_HEADER_SETS.html) compiles the headers in your header sets alone, before anything is installed.

## Limits

- It has run only on Linux, with GCC 13 and Clang 18, and with CMake 3.20, 3.28 and 4.2. Windows and macOS are untested.
- Only the Makefiles and Ninja generators work.
- The consumer is an empty program. It links the library but calls nothing in it, so an undefined symbol inside a static library goes unnoticed.
- The dependencies of your library have to be installed. A dependency that is missing on this machine is reported as not checked.
- One set of options is one check. Run it again for a shared and a static build.
- The install step is refused if one of CMake's install rules writes outside the temporary folder. Custom install scripts are not inspected.

## License

GPL-3.0-or-later, Copyright (C) 2026 Revengesuzuki. Keep the [NOTICE](NOTICE) file in copies and changed versions.
