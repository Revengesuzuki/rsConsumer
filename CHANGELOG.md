# Changes

## 3.2.0

Only fixes, and the last planned version. The first one is about your files, so please update:

- rsConsumer could write a file outside of its temporary folder. It copies a header that your build puts in front of every source file with `-include` or `/FI`. If your build writes that header outside of its own folders, with the path of the source in it, the copy could end up in a folder above the temporary one. That needs a temporary folder several levels deep, as on macOS. The copy stays inside now.
- A file that `-include` or `/FI` names without its folder was not found. If the installed headers need it, they were not reported.
- A config file that looks for a library which is not on this machine got a wrong finding if your own library has the same name and one or two letters more, such as `uv` and `uvw`. That is under "Not checked" now.
- A path in a package with a name that is too long for the file system stopped rsConsumer without a result.

Each fix has a test. What was not tried: the limits in the README.

## 3.1.0

Only fixes, no new option. What could touch your files comes first:

- An install rule could write out of the temporary folder through a symbolic link that another rule installs. Nothing is installed now in that case, and the exit code is 2.
- A symbolic link in your source with a full path to another place in your source still led there from the copy. A build that writes through it changed your file. It leads to the copy now.
- On Windows an entry in CMake's package registry stayed behind if the library makes one with `export(PACKAGE)`. It is removed now, as on the other systems. Other entries are left alone.
- If rsConsumer was started with stdout closed, its text could end up in a file that it opened.
- Linker and compiler options in a `.pc` file that write files or start a program were not all known, for example `-Wl,--error-handling-script`. They are not tried now.

With `--pkg-config --prefix`:

- If no header has the name of the `.pc` file in its path, that is under "Not checked". It was "Nothing found".
- A folder in `Cflags` that is not there is a note then.
- A `.pc` file that names no library, although one with its name is installed, gets a note.
- A wrong library name is a finding if the installed library has the name of the `.pc` file.

With `--previous`, a `.pc` file that is gone was a finding after a new major version, if another package of the library could not be compared.

Each fix has a test. What was not tried: the limits in the README.

## 3.0.1

Fixed: in two cases the library's install step could write outside of the temporary folder, although the README said that such rules are refused. Every version before this one is affected, so please update.

- `install(FILES ... RENAME ../../../name)` was not noticed, only a `DESTINATION` outside of the prefix.
- `install(CODE)` or `install(SCRIPT)` can change `CMAKE_INSTALL_PREFIX` or set `ENV{DESTDIR}`. Then the rules after it install to that folder.

Both are refused now before anything is installed, and the exit code is 2. A script that only reads these variables, or sets the prefix to the same folder, is fine.

`--json FILE` no longer replaces a file that rsConsumer did not write. The exit code is 2 and the file stays as it is. An earlier result or an empty file is replaced as before.

Known and not fixed: a rule can still write through a symbolic link that another rule has installed. See "Limits" in the README.

## 3.0.0

This is not the code that was out as 3.0.0 for a few hours in December 2026. That one is 0.3.19.

New: `--pkg-config` tries your library for people who find it with pkg-config, as Makefiles, Autotools and Meson do. rsConsumer asks pkg-config for the flags of every installed `.pc` file, compiles the headers with them and links a program to the library.

- Findings: `pc-broken`, `pc-wrong-folder`, `pc-not-filled-in`, `pc-version`, `pc-wrong-path`, `pc-header`, `pc-library-not-found`, `pc-undefined-symbols`. A header that fails is a finding only if it works with the CMake target or in your own build.
- Notes: `pc-needs-static`, `pc-fixed-prefix`, `pc-version`. Under "Not checked": `pc-odd-option`.
- `--pkg-config-only` leaves out the CMake package, for libraries that have none.
- In the JSON there is one more entry in `builds`, with `pkg-config` as its `build`.

Without the new options, the check and the exit codes are those of 2.0.0.

It needs pkg-config or pkgconf, and GCC or Clang. It does not work with Visual Studio's compiler.

`--pkg-config` was tried on 34 well-known open source libraries with 55 `.pc` files, on Linux with GCC 13. It reported no finding, and a separate script that built programs with 26 of these libraries agreed. Seven known faults, put into seven of them one at a time, were all found.

What was not tried: real libraries on macOS or Windows, and random projects. The well-known libraries are in better shape than most. With `--prefix` some faults are not noticed, see "Limits" in the README.

## 2.0.0

New: `--previous DIR` compares your library with an older version, for example the last release, and shows what its users would lose. rsConsumer installs both and does with the new one what a consumer could do with the old one. Only what worked before is a finding.

- Findings: `lost-package`, `package-breaks`, `lost-version`, `lost-target`, `target-breaks`, `lost-header`, `header-breaks`, `lost-component`, `lost-variable`, `lost-function`, `lost-pc-file`.
- After a new major version, or a new minor one for 0.x, these are notes and the exit code stays 0.
- Notes: `new-major-version`, `accepts-old-version`, `new-dependency`, `newer-standard`.
- `DIR` is the source of the older version, or a folder where it is installed. It may be inside the folder of your library, as in a workflow with two checkouts.
- `--previous-only` leaves out the other checks.
- The JSON has a new field, `versions`. It is empty without `--previous`.

Without `--previous`, the check and the exit codes are those of 1.0.0.

Functions and classes are not compared. The README names tools for that.

What was not tried: real libraries. The new findings were tested on small packages written for that purpose.

## 1.0.0

New: `--subproject` tries your library for people who add its source with `FetchContent` or `add_subdirectory`, and not with `find_package`. rsConsumer copies the source into another project, links to each library there and includes the headers. If something fails, it is tried in your library's own build, and only what works there is a finding.

- Findings: `subproject-configure`, `subproject-target`, `subproject-header`, `subproject-build`, and `headers-unreachable` for the source. If the reason may be `CMAKE_SOURCE_DIR` or `CMAKE_BINARY_DIR`, the output names the lines that use them.
- Notes: `other-name`, `builds-extras`, `common-target-name`, `writes-to-consumer`, and `changes-consumer` for the source.
- `--subproject-only` leaves out the installed library, for libraries without install rules.

Without the new options, the check and the exit codes are those of 0.3.19. If a library installs no files, the message now names `--subproject-only`.

What was not tried: real libraries. The new findings were tested on small packages written for that purpose.

## 0.3.19

Please update if you use the GitHub Action. What is checked and reported is the same as in 0.3.18.

This code was out for a few hours as 3.0.0, 3.0.1 and 3.0.2. Those releases are withdrawn. If your workflow names one of them, write `Revengesuzuki/rsConsumer@v0.3.19`.

Safety:

- The action built rsConsumer in the folder of the repository that called it. A file or link with the name `cmake` there stopped the build on Linux, and it is not ruled out that files of the repository could change the build in other ways. That matters most if you check pull requests from people you do not know. The action now builds in the runner's folder for temporary files. `path` still starts in the folder of the repository, and later steps start where they did before. All earlier versions with the action are affected.
- Text that comes from the library, such as an error message or the name of a file, can no longer be taken for a command by GitHub when rsConsumer prints it. Control characters are printed as question marks.
- With Visual Studio the program needs no DLLs of the compiler any more, which Windows could take from the folder where rsConsumer is started.

Changed:

- If a library enters its build folder in CMake's package registry in your home folder, that entry is removed at the end. Entries for other folders stay. On Windows, where the registry of the system is used, it still stays.
- The action deletes the JSON file of an earlier step before it starts, so that an old result is not taken for a new one.
- The README says who the program is for and how to try it, what rsConsumer starts and writes, and what stays if it is killed by force.
- The tools for the audits before a release are in `tests/audit`.

What was tried: the tests on Linux, macOS and Windows, packages with strange content, damaged files and about 2000 small packages written for that purpose. What was not tried: real libraries, since 0.3.2.

## 0.3.18

Three of these mistakes could change or delete files of the user, or run a program from the library that is checked. Please update.

Safety:

- On Windows, a `cmake.exe` in the folder where rsConsumer was started ran instead of the real one. That folder is often the library that is checked. Programs are now taken only from the full paths in `PATH`, on every system.
- The MinGW build deleted files outside of its temporary folder if the build of the library had made a junction to them there. Links and junctions are removed now, and what they lead to is left alone.
- On Linux and macOS, a file of the user that a link in the temporary folder led to could get write permission. That happened if the folder also had a subfolder without write permission.
- The MinGW build no longer needs `libstdc++-6.dll`, which Windows would also take from the current folder.
- A program that writes output without end, and files of several gigabytes in the installed package, or install code that doubles a variable many times, no longer use up the memory.

False alarms that are gone:

- `headers-unreachable` on macOS for a framework that installs headers in `include` too. The headers inside of a framework are listed under "Not checked".

Changed:

- A source folder with a socket or a pipe gives a result, for example while Git watches the files. Before, it could not be copied. The same goes for a folder without write permission.
- If a file of the source cannot be copied, the message names it.
- A temporary folder is removed even if the library has made a folder in it that is read-only.

## 0.3.17

This version was tried on small packages written for that purpose, and on no real library. How often the new findings of 0.3.16 and 0.3.17 are wrong on real packages has not been measured.

New:

- The note `changes-consumer` if `find_package()` changes settings of the project that calls it: compiler flags, the C++ standard, the build type, folders for output, or definitions and options for every target. Also if `CMAKE_MODULE_PATH` or `CMAKE_PREFIX_PATH` loses what the project had in it.
- The note `second-find-package` if `find_package(toy)` fails the second time in the same project, for example because the config file calls `add_library(toy::toy IMPORTED)` without `if(NOT TARGET toy::toy)`.
- `function-broken` if a function or macro of the package names a file of yours that was not installed or a target that the package does not have. Also if it uses `CMAKE_CURRENT_LIST_DIR`, which is the folder of the caller there.

Problems that were missed:

- `version-refused` for a version file that was installed in another folder than the config file, or not at all.

## 0.3.16

Not released by itself. Its changes are in 0.3.17.

New:

- `version-refused` if `find_package(toy 1.2.3)` fails, although 1.2.3 is the version of the package. Only version files that CMake's own function has not written are asked. A file with a name that CMake ignores, such as `toyVersion.cmake`, is reported in the same way.
- `library-not-found` and `fixed-prefix` for installed programs and plugins on Linux, if the system would not find a library of yours that they need.
- A program with `ENABLE_EXPORTS` that installs headers is a target now. A small plugin is linked to it, and its headers are checked. Before, that was `no-targets` and exit code 2 if the package had nothing else.
- The note `needs-language` for a package that works only if the project enables C, or that gives its consumers a C file to compile.

False alarms that are gone:

- `package-broken` if a config file enables a language for which there is no compiler on this machine. It is `dependency-not-here`.
- `config-not-found` for a version file called `toyVersionConfig.cmake`. It is `version-refused`.

Problems that were missed:

- `target-broken` for an imported plugin whose file is not there.

## 0.3.15

New:

- Packages that define no target and only variables, such as `TOY_LIBRARIES` and `TOY_INCLUDE_DIRS`, get a result. Before, that was `no-targets` and exit code 2. If only `toy_LIBRARIES` with a bare name is there and nothing tells the linker where it is, that is `library-not-found` now.
- A C library is linked to a C program too. `undefined-symbols` if that lacks something that a C++ program gets by itself, such as libm.
- The headers of a C library are compiled as C too. `needs-author-flags` if they need a macro that only your own build sets, and with `--headers` also `header-not-standalone`.
- An `undefined-symbols` note for a C++ library that has a header for C programs, if the package does not say that C++ is in it.

False alarms that are gone:

- `package-broken` if a config file looks for a library, header or program of somebody else with `find_library()` or the like, and it is not on this machine. It is `dependency-not-here`, also if the package does not ask whether the call has found something.
- `package-broken` for a component that `find_package_handle_standard_args` refuses. It is `component-not-found`.

Problems that were missed:

- `undefined-symbols` for a private library that was not installed, if an installed header declares what it defines. It was a note about something that the user has to write.

Changed:

- `package-broken` says which `find_library()` or `find_path()` call finds nothing, and where the file is.

## 0.3.14

False alarms that are gone:

- `config-not-found` for a package that another installed one loads for a component, if the name is written with a variable, as in `find_dependency(toy_${c})`, or if both config files are in one folder. It is a note.
- `forgotten-dependency` or `package-broken` for such a part, if the package that loads it for its component also loads what it needs. It is a note too.
- `leaked-path` for a path in the description of a `pkg-config` file that has a `=` before it.
- `package-broken` with the words "has another one", if a `pkg-config` file that a config file asks for needs a module that is not here. It is `dependency-not-here`, with the name of that module.
- `undefined-symbols` under "Not checked" for a target that does not build at its new place, next to the finding about that.

Problems that were missed:

- `forgotten-dependency` for a part that forgets another part, if a package that loads both was looked at before it. Parts are tried first now.
- `package-broken` if a config file looks for a package that the library installs with a slightly different name or at a place where CMake does not look, or for a part of the library that has a config file in the source and was not installed. The same goes for a `pkg-config` file of the library. It was `dependency-not-here`, with the advice to install it.
- `missing-header` for a library in a folder such as `external` or `third_party`, if the header that needs the file was installed from the same library. It was a note that called the file somebody else's.
- `needs-author-flags`, and `missing-header` for a private dependency, if the library is built with `ExternalProject`.
- `leaked-path` for `CFlags:` and for lines that go on after a backslash in a `pkg-config` file.

Changed:

- A component that was named with `--components`, and whose own package was not installed, is `component-not-found`.

## 0.3.13

False alarms that are gone:

- `missing-header` with the advice to make a dependency `PUBLIC`, if the header may belong to a target for a component that was not asked for, and that target links to something outside of the package. It is `external-header` under "Not checked" now. The finding stays if the header, or one that includes it, has the name of a target that was tried.
- `config-not-found` for a package that the library installs too, if the toolchain file or the environment names another copy with `ext_DIR` or `ext_ROOT`. The same goes for `--prefix`, there also with these names in the options.
- `forgotten-dependency` for a config file that looks for a package next to it only if a component is asked for. It is `needs-components` now.

Wrong advice that is gone:

- If two folders of the source have a `version.h`, and only one of them was installed, the `missing-header` finding named the installed one as the file at a wrong path. It names the one that was left behind.
- A header that was installed in another folder was "not installed". The finding says where it is.
- A `find_dependency()` call that comes after the targets file, or stands under a condition, was "probably missing".

New notes:

- `left-behind`, if a subfolder makes a library for consumers and none of the headers in its own `include` folder was installed.
- `documented-header` for the README of a subfolder.

## 0.3.12

False alarms that are gone:

- `config-not-found` for a package that another installed one brings along and finds itself, with `ext_DIR`, `ext_ROOT`, `CMAKE_PREFIX_PATH`, `PATHS`, `HINTS` or `include()`. It is a note.
- `headers-unreachable` next to the real finding, if consumers get an include folder of the source or build folder. The headers are under "Not checked".
- `config-not-found` for a package that the library installs too, if the options after `--` give another place for it with `ext_DIR` or `ext_ROOT`. Consumers get the installed copy now.
- A `left-behind` note for a header that belongs to a component with `EXCLUDE_FROM_ALL`.

Problems that were missed:

- `package-broken` if the config file asks for a version of a package that the library installs too, in another version. It was `dependency-not-here`, with the advice to install it.
- The `left-behind` note for a header, if others in its folder belong to such a component.

New:

- A `machine-path` note if a config file sets `ext_DIR` or `ext_ROOT` to a full path outside the package before it looks for `ext`.
- Components that `cmake --install` leaves out because of `EXCLUDE_FROM_ALL` are named under "Not checked", if there is a finding, and in the reason for exit code 2.

Also changed:

- For a library with `LANGUAGES C` only, the options of its build are read from Visual Studio's project files. A test with Visual Studio 2026 shows this too.
- The README lists the names of all notes and of things not checked, and the input `path` of the action.
- The limit about macros in C headers with Visual Studio's compiler is gone from the README. That compiler accepts the header of the old test for every consumer.

## 0.3.11

False alarms that are gone:

- `config-not-found` with a toolchain file that lets CMake look only below `CMAKE_FIND_ROOT_PATH`, or that sets `CMAKE_PREFIX_PATH` itself.
- No result with a toolchain file that stops without a variable from the command line. The consumers get the variables that the toolchain file mentions, and `CMAKE_SYSTEM_NAME`, `CMAKE_ANDROID_*` and the like.
- `undefined-symbols` for a static library that has Fortran in it. It is a note.

Problems that were missed:

- `undefined-symbols` in a library that a target only names by its path, or with `-L` and `-l`.
- `undefined-symbols` if a target names static libraries in an order in which GNU's linker does not find what they need. It is a note if two of them need each other.
- `target-broken` or `fixed-prefix` for a program that a config file imports from a place where it is not.
- `needs-author-flags` for headers of a C library that are no C++. Not with Visual Studio.
- `fixed-prefix` if a function in the config file makes a target with the old path. There was no result.
- A `targets-not-included` note for programs.

Also changed:

- `undefined-symbols` instead of `target-broken` if not even an empty program links, as with object libraries.
- A package that has only programs says so. Before, it gave exit code 2 without a reason.
- `--package` leaves out the targets of other packages, also if the named one loads them.
- With `--prefix`, `--package` and `--headers`, a header that may belong to another package is under "Not checked" and no `header-not-standalone` finding.
- `undefined-symbols` also for libraries that a config file imports as `UNKNOWN`, if the name of the file tells what it is. Not with Visual Studio.
- `forgotten-dependency` names the package to look for if it is in the same prefix.
- `package-broken` says so if the version file of the package refuses.

## 0.3.10

False alarms that are gone:

- `forgotten-dependency` for a target of a component if the config file has the name of the dependency, or of the parts of it that it asks for, in a variable, a loop or an argument of a function. It is under "Not checked" now, as `needs-components`.
- `targets-not-included` if the config file itself defines the target, but only under a condition.

Problems that were missed:

- A target that a function in the config file makes, if it has no include folder, or has nothing but links to other targets. The first gave no result, the second was left out.
- Any target with a name that the config file puts together, if CMake is 3.20.

New notes, both `headers-unreachable`:

- An installed header below `include` that no target leads to.
- A header that consumers find only by a name with a version in it, such as `<toy-1.0/toy/toy.h>`, if the source has no such folder. The target probably gives `include` and not `include/toy-1.0`.

Also changed:

- The `documented-header` note covers names with a folder that only the installed files have.
- `find-module-not-installed` instead of `package-broken` if the config file looks for the module with `QUIET` in a function.

## 0.3.9

False alarms that are gone. Most of them were about packages with components, if the check was made without `--components`:

- `forgotten-dependency` for a target if the config file looks for its dependency only when a component is asked for. It is under "Not checked" now, as `needs-components`, and the headers are checked with the dependency.
- `missing-header` for a header of a component that was not loaded, if it includes a file of a dependency. Version 0.3.8 brought this one.
- `needs-author-flags`, `missing-header` and `headers-unreachable` if the macro or the include folder comes from a target that was not loaded. The same findings also stood next to a real one about a target that does not build.
- `package-broken` if a config file calls `pkg_check_modules` for a module that is not on this machine. It is `dependency-not-here` now.
- `undefined-symbols` if the library of a component that was not loaded defines the rest. This is a note.

Problem that was missed: a header that includes a header of another target, if each target has its own include folder and the first does not link to the second. This is a `missing-header` note.

Also changed:

- `forgotten-dependency` says so if the target is in another exported file of the package or in another package of the prefix, and which file has to be included first or which package has to be looked for. Before, it always asked for a `find_dependency()` call.
- For a target such as `PkgConfig::EXT` it names `pkg_check_modules`.
- It also says so if the mistake is in a dependency, or if the package looks for the target only under a condition that is not met.
- `package-broken` instead of `forgotten-dependency` if the config file fails before it gets to its targets, for example at an `include()` of a file that is not there.
- No `left-behind` note about a header that a `missing-header` finding has already named.

## 0.3.8

Problem that was missed: `missing-header` if an installed header includes a file of a dependency, and the library links to that dependency as `PRIVATE`. The library's own build finds the file, and no consumer does. It was reported as not checked, as if the dependency were not on this machine. It still is not checked if only a test or a tool of the project includes the header, or if you have named the folder in `CMAKE_CXX_FLAGS`.

False alarm that is gone: the `same-build` note if no target was usable in either build of `--shared-and-static`.

## 0.3.7

False alarms that are gone:

- `undefined-symbols` for a static library that links to a shared library of somebody else, if that one needs another library that the linker does not find.
- `target-broken` in the same situation with compilers that do not leave out unneeded shared libraries by themselves, such as Clang on Ubuntu.
- `config-not-found` if `--prefix` names a folder inside of an install, such as `lib`. There is no result now, and the message names the right folder.
- `dependency-not-here` for a dependency in a relative `CMAKE_PREFIX_PATH` or `*_DIR` after `--`, also with `--prefix`. A relative toolchain file works with `--prefix` too.

Problems that were missed, the first three only on Linux:

- `library-not-found` if a shared library needs another one that was not installed, or that is installed in a folder the linker does not search.
- `undefined-symbols` for shared libraries.
- `fixed-prefix` if a shared library finds another one only by the old install path.
- `forgotten-dependency` for a target that the package names only in a generator expression such as `$<TARGET_PROPERTY:dep::dep,...>`. It was `target-broken`.
- `headers-unreachable` if the include folder of the targets exists but has no header in it, and the headers are in another one.
- `needs-author-tree` for a thin archive, which has only the names of the object files in the build folder.

Also changed:

- `library-not-found` instead of `target-broken` if a target names the full path of a library that is not there.
- Several targets that fail because they link to the same broken one give one finding, which names the others. Before, each had its own, with the same mistake.
- A finding about a target that does not build always shows the end of the build output, if no error in it was recognized. Before, a missing file gave a finding without any explanation.

## 0.3.6

Problems that were missed:

- `needs-author-flags` if the header belongs to a target with an include folder of its own, or to the fifth or a later target with a macro of its own.
- `needs-author-flags` for a header that compiles only after the author's precompiled header or another file that the author's build includes first, or with a flag such as `-mavx2`. This is a note, unless a macro is missing too.
- `package-broken` if the project's own `FindX.cmake` is installed and the config file does not add its folder to `CMAKE_MODULE_PATH`. It was reported as not checked, as if the dependency were missing on this machine.
- `find-module-not-installed` if the config file looks for the package with `QUIET` and gives up without it. The finding was `package-broken` and did not name the module.
- `find-module-not-installed` named only the first of several modules.

Also changed:

- `--headers` does not report a header again if `needs-author-flags` has named the flags that it lacks. A header that only needs a newer standard is a note now and no longer a finding.
- The lines below `forgotten-dependency` are those about the dependency, also if CMake complains about something else first.

New: a `fixed-prefix` note for a CMake file that contains the old install path, if nothing here has needed it.

## 0.3.5

False alarms that are gone:

- `documented-header` for a header of an option that is off, if CMake builds its name in a loop or installs its whole folder.
- `leaked-path` for a path in a condition or a message of a config file, and in a comment at the end of a line in a pkg-config file. The first two are notes.
- `leaked-path` for the private include folders that CMake writes down for a C++20 module. This is a note. A header that the module needs from there is still a finding.
- `undefined-symbols` for a function that the program has to define, if it returns a `std::string` and GCC built the library.
- `undefined-symbols` if the library that defines the rest links to this one only by way of a third.
- `no-headers` for a library that installs its module in a `.cpp` file.
- A `left-behind` note for a header that is installed under another name.

Problems that were missed:

- `undefined-symbols` was only a note if the headers have a function or an operator of the same name in another namespace.
- `undefined-symbols` in a library that GCC built with link-time optimization. If the linker cannot read the objects, that is reported as not checked now.
- `documented-header` if a CMake file mentions a header with a longer name, such as `score.h` for `core.h`, and for `# include` with a space.
- `leaked-path` for `#include` lines in module files and in files such as `.ipp`.
- `missing-header` in a module file with the extension `.cpp`. For a module in a `FILE_SET`, the finding was `target-broken` and did not name the header in the source.

New: a `documented-header` note if the README asks for `<toy/toy.h>` and consumers get the same file only as `<toy.h>`.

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
