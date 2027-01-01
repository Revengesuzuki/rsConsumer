# rsConsumer plan

25 December 2026. The plan, the trial behind it, and what changed once the first version was written.

Your library builds and installs. Can anyone else use it?

## What the trial showed

I took a seeded random sample of 90 C++ projects from a public list of 307 that install an exported CMake package. A throwaway script installed each one on Linux with GCC 13, moved the prefix, hid the source and build trees, then built a small consumer for every exported target and compiled every installed header alone.

| Result | Projects |
|---|---|
| Installed and tested | 72 |
| Did not configure or build in my environment, so not tested | 17 |
| Did not finish | 1 |

Of the 72 tested, 12 had at least one strong finding. I read each one by hand:

| Finding | Projects | Checked how |
|---|---|---|
| A plain consumer cannot use the package | 4 | Rebuilt from a fresh clone; the author's own build and install exited 0 each time |
| The package stops working once the prefix is moved | 2 | Worked at the original path |
| An installed CMake file points into the build directory | 1 | Read the file |
| An installed header includes a file that is not where it says | 4 | Read the header; all in internal, experimental or deprecated folders |
| False alarm | 1 | The header belongs to an optional third-party library |

The four unusable packages had two forgotten dependencies, one empty include path and one config file in a folder `find_package` does not search. That last project documents a workaround in its README.

Compiling every header alone is too noisy to fail a build. 31 of 71 projects had such headers, 896 in total, and the ones I looked at were mostly internal pieces. It will be off by default.

Limits: one sample, one compiler, one system, default options. The names of the projects stay out of this repository until their owners have been told.

## What already exists

| Tool | Covers | Leaves open |
|---|---|---|
| KDE `ECMInstalledLibraryCheck` (August 2026, maintained) | Generates a consumer, links a target, compiles listed headers alone | You add it to the project and list the headers. A same-machine build does not notice a leaked path |
| CMake `VERIFY_INTERFACE_HEADER_SETS` | Headers in header sets, each alone | Needs header sets, runs before install |
| nixpkgs `hasCmakeConfigModules` | Runs `find_package` | Links no target; needs Nix |
| Conan `test_package` | Builds a consumer written by hand | Needs a recipe; by default tests the config Conan generates |
| vcpkg post-build checks | Paths into vcpkg's own folders | Compiles no consumer |

The KDE module does the core job well for a project that adopts it, and the README will say so. rsConsumer is for checking a library without editing it. It finds targets and headers itself, moves the prefix, and names the cause. GitHub's repository search, checked afterwards with 16 different queries, showed nothing that does the same job. The closest result is a small script for one problem, export files that load the package config twice.

## First version

```
rsconsumer check path/to/source [-- cmake options]
rsconsumer check --prefix path/to/installed
```

1. Copy the source to a temporary folder and configure once in a clean build directory. In one project a second configure hid the bug.
2. Refuse to install if an install rule points outside the temporary prefix. CMake's `CMAKE_ERROR_ON_ABSOLUTE_INSTALL_DESTINATION` stops before the file is written; I tried it. It also stops on absolute paths inside the prefix, so rsConsumer has to tell the two apart. Custom install scripts can still write anywhere, so the README must say that.
3. Install, then move the prefix and hide the source and build copies.
4. Find each package config and the targets it exports. Build one consumer per target.
5. If a consumer fails, try again at the original path. This separates "broken" from "breaks when moved".
6. Search installed CMake, pkg-config and header files for paths from the author's machine.
7. Resolve the `#include` lines of installed headers. Report a file that exists in the author's tree but cannot be reached from the installed package.

Every finding prints the installed file, the line, and the compiler or CMake message.

| Finding | Exit code |
|---|---|
| Package not found, target unusable, forgotten dependency, unreachable header, leaked source or build path | 1 |
| Breaks when moved | 1, unless `--allow-fixed-prefix` |
| Broken include in `detail`, `impl`, `internal`, `experimental` or `deprecated` folders | Note only |
| Third-party header not on this machine, header for another system, target or component not reached | "Not checked", never "passed" |
| Nothing could be tested, or the library itself did not build | 2 |

An absolute `prefix=` line in a `.pc` file is normal and is not reported.

## Decisions made while writing it

- An include with angle brackets and no folder, such as `<uv.h>`, counts as the project's own file only if the author's build would have found it. Otherwise an adapter header named after the library it adapts is a false alarm.
- In a prefix that other packages share, a file with the same name elsewhere is a note, not a finding.
- Two findings were added after the second sample: targets exported without any config file, and a config file that never includes its targets.
- A broken header in `detail`, `experimental` and similar folders is a note even if the file was forgotten.
- The author's compile commands are read, so the library is configured with `CMAKE_EXPORT_COMPILE_COMMANDS=ON`.

Measured with the first version: 7 of 72 projects in the first sample and 9 of 67 in the second had findings, and all 16 were real after a hand check. The second sample showed one false alarm, since fixed.

## State on 26 December 2026, version 0.2.0

Done: fault injection (results in the README), GitHub Action, JSON, `--shared-and-static`, five samples, tests on Windows and macOS.

Decisions from this round:

- A missing header that the README or an example asks for is a note if a CMake file names it. In the third sample such headers belonged to an option that was off, and that was a false alarm. If no CMake file names it, the README asks for it and most of its folder was installed, it is a finding. Examples are weaker evidence, because they often use private headers.
- A config file inside a prefix of its own, such as `lib/kit/lib/cmake/foo`, is a note. This was the other false alarm.
- Undefined symbols in a static library are a finding, unless the library's own headers declare them and no installed library defines them. Then they are hooks for the user.
- A macro that only the author's build has is a finding. A newer C++ standard is a note, because consumers often choose one themselves.
- The third sample had two false alarms in 59 projects before the fixes, above the limit of one in 50 set below. The fourth and fifth, from another list, had one in 114.
- The header `process.h` was renamed to `run.h`, because Windows has a system header with that name and MinGW's pthread.h includes it.
- On Windows the temporary folder can have a short name such as `RUNNER~1`, and CMake writes long names. All paths are made long first. Makefiles for MinGW do the reverse for folders with spaces, and keep the include folders in a response file.
- A path of the build folder in a config file is a finding only if CMake runs that line. `--trace` tells. Many config files keep a second part for use from the build folder.
- A static library that lacks symbols which another library of the package defines, while that one links to it, is split on purpose. That is a note.
- The workflow for Windows and macOS takes 1 minute on macOS and 9 on Windows. It runs before a release and not otherwise.

## State on 26 December 2026, version 0.3.0

Done: header checks with MSVC, better notes for forgotten headers, the action on Windows and macOS, two more samples, and the table of faults measured again with the current code.

Decisions from this round:

- MSVC gets its own options for the same two questions: `/P` to follow includes, `/Zs /FI` to compile one header. For Visual Studio's generators, which write no compile_commands.json, the options are read from the `.vcxproj` files. MSBuild tells the folders of the standard headers only to the programs it starts, so a small target prints `INCLUDE`.
- A forgotten header that nothing includes stays a note. In the sixth sample, one header that no CMake file mentions looks like an oversight, and another one had been left out on purpose. Only a comment in a file for another build system says so. It is a finding only if the README asks for it.
- What counts as nearly everything around a header: all but one, or four of five, of the headers below the folder that the installed paths start from. Outside of folders such as `include` it takes at least four installed headers, and something next to the header has to be installed. Without that rule, `sandbox/` and `contrib/` gave notes.
- A header in the source counts as installed if the path ends the same way or if the text is the same, because some projects install into another folder.
- An example can include private headers, so it counts only if the headers next to it were installed. The README and the manual count without that. Only a manual at the top of the source counts, bundled libraries have one too.
- A header of the library that is also in a system folder is not enough. An older copy of the library may be installed there.
- Tests on Windows run three times: MSVC with Ninja, MSVC with project files (11 tests, because each takes a minute), MinGW with Ninja. That is 18 minutes. The workflow can be started for one system.

## State on 26 December 2026, version 0.3.1

Done: the audit of the code and the README. Each mistake got a test that failed with 0.3.0 first. The changelog lists them.

Decisions from this round:

- A package that gives its include folder only in `Foo_INCLUDE_DIR` gets a note, `headers-unreachable`. It works for consumers who read its manual, so it is no finding. The name in capitals counts too. The headers are then checked with that folder. If the folder does not exist, it stays a finding, and the evidence shows the value.
- `--config` goes to `cmake --install` only for generators with several configurations. With the others CMake knows what it built, and a wrong name silently leaves out files. All samples were Release builds, so none of them showed this.
- The consumers get only settings that everything in a program has to share: compiler, toolchain, system, build type, sanitizers, `-stdlib`. Other flags stay with the library, otherwise a forgotten macro would not show.
- A dependency in the wrong version says something about this machine, not about the package. It is reported as not checked.
- A `$<LINK_ONLY:...>` in the links of a static library is a real link.
- If an installed header has the name that the README asks for, nothing is said about another header of that name.
- Four more tests run with Visual Studio's project files, so 15. The workflow now takes 24 minutes on Windows and 3 on macOS.
- `-G` accepts Makefiles, Ninja and Visual Studio. The README said that Xcode works with fewer checks, and nobody had tried it.

## State on 26 December 2026, version 0.3.2

Done: shorter tests, more small libraries for the rules of 0.3.1, and a second reading of the code and the README.

- Most of the time on Windows went into CMake's examination of the compiler, once for every small project. An empty project is configured once now, and the others start with a copy of its cache and its compiler files. The cache of such a project is the same as that of one made from nothing, compared line by line on Linux with CMake 3.20, 3.28 and 4.5.
- The workflows run the tests with the program that the action has built, and do not build it again. Together with the point above, the Windows job went from 24.5 to 13 minutes, with more tests than before. One check with Visual Studio's project files went from 70 to 25 seconds, with four running side by side.
- Every kind of finding and every option that changes a check has a test now, 22 tests are new. Before, seven kinds had none.
- A package that asks for a newer version of a dependency than the library itself was built with is a finding. If the library found another copy, or none, it stays "not checked".
- A module file is followed like a header, but the compiler only preprocesses it.

## State on 26 December 2026, version 0.3.3

Done: 111 small packages for five situations that the samples hardly contain, with the expected answer written down before each run. The situations are Debug and Release in one prefix, several configurations in one build folder, components, installs that were moved or are reached by a link, and paths with spaces, Turkish letters or special characters. Every command in the README and every input of the action was run too. The mistakes got tests that failed first. The changelog lists them.

- The small projects get one configuration, the one that was built. CMake complains about the others when it writes the build files, and for a library installed once that says nothing.
- Names given with `--components` come from the user. If a package refuses them and there is no other error, the answer is "not checked". A second error, such as a file that cannot be included, stays a finding.
- A package is asked without components only if it refuses them and no CMake file beside its config file reads them.
- If the config file that was found is not the only one with that name, the others are named under "not checked". They are not loaded by force, because some of them are helpers.
- `--package` also builds against dependencies of the package that are in the same prefix, because the package loads them. That was already so.
- A temporary folder with `[`, `;`, `$` and the like gives no result. CMake's own exported files fail there.
- On Windows a manifest asks for UTF-8. Without it, a letter such as `ğ` in the path of the temporary folder stopped the program. The tests have a folder with such letters. With MinGW they are letters that western Windows knows, because its assembler cannot open other paths.
- Visual Studio's compiler writes paths in the code page of the system and changes letters that it lacks. So a path in its messages is compared letter by letter only where the letters are ASCII. A run on Windows showed this, wine had not.
- The tests also pass with Ninja Multi-Config as the generator of all of them, on Linux.

## State on 26 December 2026, version 0.3.4

Done: the whole code was read again, and 54 more small packages were tried, for aliases, required and optional components, header-only libraries, chains of dependencies, two versions in one prefix, and some of these in folders with spaces and Turkish letters. The changelog lists the mistakes.

- Targets that no config file includes are a note and not a finding, because no random sample has shown how often that is on purpose.
- The words of CMake's errors count, and not the words in a path. The search for "component" had looked at both.
- One more search for tools that do the same job found nothing new. KDE's module is still the closest.

## State on 26 December 2026, version 0.3.5

Done: 112 small packages for five rules that had few tests: `undefined-symbols`, `left-behind`, `documented-header`, `leaked-path` and C++20 modules. The expected answer was written down before each run. Version 0.3.4 gave another answer for 38 of them. In 35 the program was wrong, often by the same mistake, and the changelog lists those. In the other three I had expected the wrong thing, or it is a known limit. The packages were run with GCC and with Clang.

- A function counts as a hook for the user only if the headers mention its namespace too. The namespace can also come from a macro of the package.
- A config file that asks if it is in the build folder does no harm, so a path in `if()` or `message()` is a note.
- If nothing from a header's folder was installed and a CMake file mentions the folder, an option may be off, and the missing header is a note.
- CMake exports the private include folders of a target with modules. Consumers build without them if no module needs a header from there. I tried that with a program that imports the module.
- The README's `<toy/toy.h>` that consumers get as `<toy.h>` is a note and not a finding, because no random sample has shown how often that is on purpose.
- A module file that was not installed is still not noticed. A rule for it has to read `import` lines, and it would need a sample too.

## State on 26 December 2026, version 0.3.6

Done: 75 small packages for `needs-author-flags`, `fixed-prefix`, `find-module-not-installed` and `--headers`, in the same way as for 0.3.5. Version 0.3.5 gave another answer than expected for 18 of them, and each time the program was wrong. Two more showed mistakes in the new rule for modules before it was released.

- `-std` and `-D` are tried first. Other flags of the author's build count only if those do not help, because some of them name files of the build folder.
- A header that needs the author's precompiled header is a note. Users may include the same headers before it, and then nothing breaks.
- The old install path in a CMake file is a note. A variable with that path may never be read.
- Modules that CMake has not complained about yet are named only if the config file always looks for them and CMake has no module of that name.

## State on 26 December 2026, version 0.3.7

Done: 161 small packages, most of them for `library-not-found`, `wrong-include-dir`, `needs-author-tree` and `--prefix`, and 46 for config files, components, shared libraries, pkg-config files and packages without headers. The expected answer was written down before each run. Version 0.3.6 gave another answer for 45 of them. In six more the expectation was wrong and the program was right.

- What a shared library needs is found by linking it with `--no-as-needed`. The empty program for a target is linked with `--as-needed`, so that the answer is the same with GCC and Clang. The linker decides what is missing. A library that the build made and did not install is a finding. If it comes from somewhere else on this machine, nothing is said. If the linker finds it at the old path, that is a `fixed-prefix`, so `--allow-fixed-prefix` applies.
- An undefined symbol belongs to the shared library that the linker names, not to every target that links to it.
- `--prefix some/lib` stops the check only if the package loads with one of the folders above it.
- Relative places are made absolute for the small projects only. The library gets them as they are, because a name such as `TOY_INSTALL_DIR` can be a folder below the prefix.
- A relative `*_ROOT` depends on the folder where CMake is started, so it does not work for the library here. The message is CMake's.

## State on 26 December 2026, version 0.3.8

Done: 49 small packages for `external-header`, shared libraries with several configurations in one build folder, and `--shared-and-static`. Version 0.3.7 gave another answer than expected for 17 of them, and each time the program was wrong. All but one were about headers of a dependency.

- CMake's file API says which source files belong to an installed library. Only those show what a header needs. A header that only a test includes can be meant for users who have the dependency.
- The finding is a `missing-header`, because the subject is an `#include` line, and no new name is needed.
- If the library has only headers, no source file shows what they need, so the file stays "not checked".
- Shared libraries with several configurations made no mistakes in 11 packages.

## State on 26 December 2026, version 0.3.9

Done: 184 small packages for places where rules meet: header-only libraries with a dependency, packages with several export sets, dependencies that the config file finds only for a component, C libraries, pkg-config, and `--shared-and-static` or several configurations with components. The expected answer was written down before each run. Version 0.3.8 gave another answer for 85 of them. In ten the expectation was wrong and the program was right. The others were false alarms, wrong advice or a missed problem, often the same one several times. They were run with GCC and Clang, and with CMake 3.20, 3.28 and 4.2.

- If a target lacks another one, the consumer is built once more and also looks for every package that the installed CMake files name, conditions or not. If that helps and the package reads components, the target is "not checked". If it does not read components, it stays a finding, because no consumer can know the condition.
- What a target that was not loaded would give to consumers is read from its exported file. The headers are tried with that too. It can only take an alarm away or lead to more headers, because a header is broken only if no target makes it work.
- Only the source files of libraries that a consumer could link to show which folder of a dependency a header needs.
- A header that needs another target's folder is a note, because no random sample has shown how often that is on purpose.
- If `--components` names one component and the package needs a second one for it, the answer stays "not checked". Some packages expect the user to name both.

## State on 26 December 2026, version 0.3.10

Done: 209 small packages for `--headers` with components, include folders with a version in their name, and packages that set targets up in a function. The expected answer was written down before each run. With CMake 3.28, version 0.3.9 gave another answer for 35 of them. In seven the expectation was wrong and the program was right. With CMake 3.20 it had no result for 20 more, because that version cannot list the targets a function has made. They were run with GCC and Clang, and with CMake 3.20, 3.28 and 4.5.

- `--headers` with components made no mistake.
- If the name of a dependency is in a variable, the words that the CMake files put in lists or give to functions are tried, but only those that start like the missing target. For `Dep::dep` that is `Dep` and not every word.
- With CMake 3.20 the names of targets come from its trace. That costs two more runs of CMake each time a package is loaded for that list.
- A header that no target leads to is a note, for the same reason as a header that needs another target's folder. There is no note while a target is broken, or if a config file written by hand may define targets that were not seen.
- A folder with a version is only named if the source does not have it. `toy/v1.2/api.h` can be on purpose.
- If a macro in the config file calls `return()` before the targets are loaded, the answer stays "no result". Nothing shows that the author did not want that.

## State on 26 December 2026, version 0.3.11

Done: 57 small packages for config files written by hand without `install(EXPORT)`, version files, and `--prefix` with several packages in one folder. Version 0.3.10 gave another answer than expected for nine of them, and one expectation was wrong.

Then 203 more: 84 for library files that a target only names, and 119 for toolchain files with components, libraries that install programs too, and several languages in one package. The expected answer was written down before each run. The code from before gave another answer for 102 of them. In 18 of the 203 my first expectation was wrong or not complete. They were run with GCC and Clang, and with CMake 3.20, 3.28 and 4.5.

- What a target names is read with CMake's own `file(GENERATE)`, because only CMake can tell what `$<$<CONFIG:Release>:...>` gives. `.lib` files are left out, because nothing tells an import library from a static one.
- With `--prefix` a named file counts only if it has the name of the package in its own. It can belong to somebody else.
- A wrong order of static libraries is a finding, because a program that calls the later one does not link. If two libraries need each other it is a note. Such packages work as long as nobody calls the second one directly.
- The places that a toolchain file sets are kept, and the prefix is added to them. A user of such a toolchain would install the library where it looks.
- A variable counts as one for the toolchain if the toolchain file, or a file that it includes, mentions it outside of comments. Names that begin with `CMAKE_` or `BUILD_` are not taken from there.
- A program that is not where a config file says is a `target-broken` finding. Files that CMake exports check that themselves.
- If a library has Fortran in it, CMake exports that, and consumers who enable Fortran get its runtime libraries. So it is a note. If the config file was written by hand and says nothing, it is a finding.
- A header is compiled as C only if it is no C++ and the library has C files.

The Windows job took 41 of its 45 minutes for 0.3.10, so the MinGW step runs only the tests about libraries, paths, flags and the program itself. It takes 29 minutes now.

One run on Windows and macOS, on 27 December: everything passed except `macro_forgotten_in_c_header` with Visual Studio's compiler and Ninja, 1 test of 220. A C header that is no C++ and lacks a macro gave no finding there. The same test passes with MinGW on Windows. On Linux, clang-cl with the options of cl gives the finding too, so the cause is in what cl itself answers, and it is not known yet. The test is left out for that compiler, and the README names the limit. A second run on Windows, without that test, passed on the same day, and 0.3.11 was released after it.

## State on 27 December 2026, version 0.3.12

Done: the three gaps that 20 packages which wrap another one had shown, then 56 small packages for config files made for the build folder, packages that bring a dependency along, installs with components, and dependencies fetched with `FetchContent`. The expected answer was written down before each run. The code from before gave another answer for 14 of the first 29. Of the other 27, two of my expectations were wrong, and four answers were right but did not say that a component had been left out, and one note was not needed. They were run with GCC and Clang, and with CMake 3.20, 3.28 and 4.5. Ten more for `--shared-and-static` with components, and six of these packages again with `--prefix`, showed no new mistake with GCC and CMake 3.28. The last twelve were for `EXCLUDE_FROM_ALL` in subfolders and for packages that bring others along and have components. They showed two mistakes in the new rules, and one more in an answer that I had expected wrongly myself.

Then 32 for bundled packages with a version file, header-only libraries in several components, several notes in one package, and a dependency that the library installs too. The code gave another answer for seven. In two of these the expectation was wrong. The others were two mistakes: a wrong version of a bundled package was "not checked", and a place given after `--` hid the installed copy. They were run with GCC and Clang, and with CMake 3.20, 3.28 and 4.5.

- If consumers get only include folders of the source or build folder, that path is the mistake. The headers are "not checked" then.
- `ext_DIR` and `ext_ROOT` with a full path outside of the package are a note and not a finding, because `find_package` goes on looking if nothing is there. A full path after `HINTS` or in `CMAKE_PREFIX_PATH` does no harm and is not mentioned.
- A package that find_package does not find is a note if another installed package says where it is and loads, or refuses only because no component was named. If that one only looks for it and gets along without it, it stays a finding.
- If a package asks for a version that its own bundled copy does not have, that is a finding. Installing the right version elsewhere would help one machine, and the package is still wrong.
- A package that asks with `QUIET` for a version that its bundled copy does not have, and goes on without it, gets the note only.
- A finding stays a finding if the missing file belongs to a component with `EXCLUDE_FROM_ALL`. A plain `cmake --install` gives consumers a broken package. The component is named under "Not checked".

The test that found nothing with Visual Studio's compiler for 0.3.11 has the line `TOY_INT new;` in a C header. My guess was that `/w` hides the missing type. That was half right. The run on Windows asked the compiler itself:

- As C++ the line has one error only, C4430, the missing type. The word `new` after a member is accepted.
- `/w` does not hide C4430. `/external:W0` does, and CMake gives that option for the headers of an installed package. So the header compiles as C++, for rsConsumer and for every consumer.
- `TOY_INT size;` is an error (C3646) for external headers too, and as C both lines are errors.

So no finding is the right answer there, and nothing in the rules was changed. `macro_forgotten_in_c_header` has an array with a size from the macro now. It passes with Visual Studio's compiler, also with project files. The old header is `type_forgotten_in_c_header`, for the other compilers only.

The first run on Windows and macOS failed, because `tests/unit.cpp` used `std::find` without `<algorithm>`. GCC 13 and Clang 18 let that go, and GCC 15 on Windows does not, so no test ran with MinGW. GCC 14 shows the error on Linux too. All tests had passed on macOS and with Visual Studio's compiler in that run. A second, shorter run had only the MinGW step, and it passed.

## State on 27 December 2026, version 0.3.13

Done: the three subjects that 0.3.12 had left open. 92 small packages first: 28 for headers of others in packages with components, 30 for toolchain files with bundled packages, 34 for projects in subfolders that install their own headers. Then 54 against the new rules and with the subjects mixed. The expected answer was written down before each first run. 0.3.13 gives another answer than 0.3.12 for 37 of the 146.

In 13 of them my package or what I had written down was wrong. Five packages did not configure, a sixth did not build, and I corrected them. In seven the answer was right and the text or the note was not the one I had expected. All 146 were run with GCC and Clang, as Release and Debug builds, and with CMake 3.20, 3.28 and 4.2. Two need CMake 3.23.

- A target that was not tried can be the one that gives a dependency to its consumers. If it links to something outside of the package that no tried target links to, a header without that dependency is "not checked". `Threads::Threads` does not count, because it gives no folder.
- The finding stays if the header, or one that includes it, has the name of a target that was tried. `core.h` belongs to `core`.
- This loses one kind of real mistake: `toy/toy.h` includes the headers of all components, and consumers of `core` alone cannot use it. rsConsumer 0.3.12 reported that by accident, with the same message as for the false alarm. Now it is "not checked".
- Not noticed before and not now: `core` hides a dependency, `net` passes it on, both give the folder `include`, and `net` was asked for. The README says so.
- The names `ext_DIR` and `ext_ROOT` are dropped in the small projects if they lead out of the prefix, for the package that is looked at, and for every package that the library installs. A place inside the prefix stays, because it selects one of two versions there.
- A private static library in a subfolder is often exported only because the linker needs it. If all others link to it only for the linker, nothing is said about its headers. The same goes for a target without an include folder.

## State on 27 December 2026, version 0.3.14

Done: 158 small packages for the three subjects that 0.3.13 had left open. 25 for libraries whose components are packages of their own, 26 for `pkg-config` files next to a CMake package, 31 for libraries that another project builds with `ExternalProject`, and 76 against the new rules and with the subjects mixed. The expected answer was written down before each first run. 0.3.14 gives another answer than 0.3.13 for 51 of the 158.

In 10 of them I had written down a wrong exit code, and in 13 more another name for a finding or a note. Five packages were not built as I had meant them, and I corrected those. All 158 were run with GCC and Clang, as Release and Debug builds, with Makefiles, Ninja and Ninja Multi-Config, and with CMake 3.20, 3.28 and 4.5. The answers were the same. The installed ones were also checked with `--prefix`.

- A part is tried with its own package before the package that loads all parts. That one can hide what a part forgets.
- A part that fails alone is a note if another package loads it for its component alone, and the target then builds. If toy has to be asked for `core` and `net` to make `net` work, it stays a finding, because nobody tells consumers that.
- Which component that is comes from the name: `toy_${c}` and `toy_net` give `net`. The answer counts only if a small project with that component gets the target.
- "Not checked, install it" was the answer for every package that CMake does not find. Now it is a finding if the library installs that package, or has a config file for a part of itself in the source. A part of `toy` is `toy_net` or `ToyNet`, and not `toyota`. Copies of other people's libraries in the source stay "not checked", because consumers may have those from elsewhere.
- The old install path in a `pkg-config` file is not mentioned. Nearly every such file has it.
- Projects inside of the build get `CMAKE_EXPORT_COMPILE_COMMANDS` from the environment. They have no answer of CMake's file API, so the object files tell which sources belong to a library.
- What such a project installs while it is built is not looked at first. If its prefix is a real folder, it writes there, as it would without rsConsumer. The README says so.

One run on Windows and macOS, on 27 December, and everything passed. The Windows job took 38 of its 45 minutes, 10 more than for 0.3.13. If more tests come, the steps for MinGW and for Visual Studio's project files have to run fewer of them.

## State on 27 December 2026, version 0.3.15

Done: 158 small packages again, for the three subjects that 0.3.14 had left open and one that came out of them. 41 for C libraries with C++ wrappers, 36 for several build types in one prefix, 30 for config files that work like a find module, 34 for packages that give only variables, and 17 with the subjects mixed. The expected answer was written down before each first run. 0.3.15 gives another answer than 0.3.14 for 54 of them. 33 of these had no result at all before.

In 13 packages something was wrong that I had not meant, mostly a namespace with the name of a C function, and I corrected them. In 8 more I had forgotten a note. They were run with GCC 13, GCC 14 and Clang, as Release and Debug builds, with Makefiles, Ninja and Ninja Multi-Config, and with CMake 3.20, 3.28 and 4.5. Where the answers differ, the package itself depends on the build type, or on a C standard that CMake 3.20 does not know.

- C libraries: every small program was C++, and `g++` links libm and sets `_GNU_SOURCE` by itself. So a C library that forgets libm looked fine. Now a C program is linked too, if all source files of the library are C or CMake exports that.
- A header of such a library is compiled as C only if it is for C: it has `extern "C"`, or a C file of the author includes it. A wrapper that is called `.h` is left alone.
- Several build types: no mistake found. 27 of the packages were installed as Debug and Release into one prefix and checked with `--prefix` as Release, Debug and RelWithDebInfo. The answers were right for each type.
- Packages with variables only: the small projects make one target of the variables, so that all rules hold for it. Folders that are not there are left out, because `include_directories()` takes them.
- `find_library()` in a config file: whose file it looks for is told by the name. It is the library's own if it is installed at another place, if the build has made it, or if it is nearly the name of an installed one. Everything else is "not checked".
- Not noticed: a package with `TOY_INCLUDE_DIRS` that installs a library and names it nowhere.

The Windows tests have two jobs now, `windows-cl` and `windows-other`, and each part can be run alone. With MinGW only the tests about the compiler, the linker and file names are left, 62 of 106. The jobs take about 25 and 13 minutes.

The runs on Windows and macOS, on 27 December, showed one mistake in the code and two in the tests. Visual Studio's linker writes `EXT_LIBRARY-NOTFOUND.lib`, and the rule for `-NOTFOUND` did not know that ending. GCC 15 takes C23, where `bool` needs no header, so that test has `wchar_t` now. And Apple's compiler had turned a `std::string` of a test into a number, so nothing was missing in the C program. After that all three jobs passed. The last change, in that one test, was run on macOS and Linux only.

## State on 27 December 2026, version 0.3.16

Written and tested on Linux in the branch `next-0.3.16`.

Done: 112 small packages for the three subjects that 0.3.15 had left open. 46 for programs and plugins that need libraries or take plugins, 34 for version files that CMake's own function has not written, and 32 for languages and policies. The expected answer was written down before each first run. 0.3.16 gives another answer than 0.3.15 for 30 of them. 19 of these had a mistake that a consumer runs into, and 0.3.15 ended with "Nothing found". 5 more had no result at all.

- Programs and plugins: nobody links to them, so the linker never looks at what they need. Now the program reads that from the ELF files itself, on Linux, and searches where the system would: the RPATH, the folders of the system, and `lib` in the prefix, because a system that has the prefix in its search path finds that one.
- Nothing is said if a library is in another folder and an installed file mentions `LD_LIBRARY_PATH`. The same goes for a plugin if a program or library of the package finds the library before.
- A program with `ENABLE_EXPORTS` is a target if it gives an include folder or if headers are installed. The first try took each of them, and then a program that has it only for backtraces got `no-headers`.
- Version files: the package is asked for the version that it names. If that is still `@PROJECT_VERSION@`, or none at all, it is the version of the CMake project. A version that is no number, such as `1.2-beta`, is not asked for.
- Version files with the text of CMake's own function are not asked, to save time. Somebody who has edited such a file gets no finding.
- Languages: a config file that enables a language without a compiler here was a false alarm. A package that needs C from a project with only C++ gets a note. If the library is a C library, it gets none.
- Policies: no mistake found. `cmake_minimum_required()`, unknown policies and a `PUSH` without `POP` are all reported already.
- Not noticed: a config file that changes `CMAKE_CXX_STANDARD` or `CMAKE_CXX_FLAGS` of its consumers.

In 7 packages my expectation was wrong, or the package was not what I meant, and I corrected that. Among them are two languages without a compiler, where the answer is exit code 2 and not 0, because nothing could be tried.

They were run with GCC 13, GCC 14 and Clang, as Release and Debug builds, with Makefiles, Ninja and Ninja Multi-Config, and with CMake 3.20, 3.28 and 4.5. The answers differ for four of them, because of the CMake version that the package asks for or because Clang has no OpenMP here. All tests passed on Linux with GCC 13, GCC 14 and Clang, and those about C also with `-std=gnu23`. For Windows the sources were only compiled, with a MinGW cross compiler.

It was not released by itself. Everything is in 0.3.17.

## State on 31 December 2026, version 0.3.17

Released, together with everything from 0.3.16.

Done: 52 small packages, 38 for packages that change settings of their consumers and 14 for version files at another place. The expected answer was written down before each first run. 0.3.16 gives another answer for 30 of them.

- The project that enables only C++ now has settings too: C++23, and a folder of its own in `CMAKE_MODULE_PATH` and `CMAKE_PREFIX_PATH`. If the config file fails there, it is tried again without the settings, so a package that refuses C++23 gets no note.
- `changes-consumer` is a note. The package works, and some do this on purpose.
- Settings that the package puts back, or sets only if the project has not, are not reported. The same goes for a package that it looks for: the name of the setting has to be in one of its own CMake files.
- A version file that was not installed counts even if it was only meant for the build folder, because `find_package(toy 1.0)` fails with the installed package.
- The first try looked only at C++ and only in the folder of the config file. It missed `CMAKE_C_FLAGS`, a CMake file in another folder, a config file that asks for C++20 because that was the standard of the small project, and a version file that lies in the source folder.
- Not noticed: a config file that sets C++23, and variables with names of the package or short names such as `VERSION`.

After that, 47 more packages: 10 with two config files that load each other, 5 for a second `find_package`, 11 for functions, and 21 that turn the new rules round to find false alarms. The answers were written down before here too.

- Two config files: no mistake found.
- A second `find_package` fails if the config file makes its targets without asking whether they are there. The files that CMake exports do ask. This was a finding first. Then 25 of the tests failed, because their packages, most of them written as good examples, had the same mistake. So it has to be common, and a project that asks only once never sees it. It is a note now.
- Functions are read and not called. The first try had four false alarms: a file that is `OPTIONAL`, a file that the function writes, a function that sets `CMAKE_CURRENT_LIST_DIR` itself, and a target of a package that the function looks for. All are gone.
- Not noticed: a function that calls another one of the package with wrong arguments, and variables that are not visible where the function is called.
- `function-broken` is a finding, because whoever calls the function gets an error. Nobody has measured how many real packages have it. If the sample is made, this is what to look at first.

All tests passed on Linux: 366 with GCC 13, 368 with GCC 14, which also builds modules, and 364 with Clang. Those about C passed with `-std=gnu23` too, and the new ones with CMake 3.20 and 4.5. On macOS all tests passed too. On Windows the first run showed four that failed with Visual Studio's compiler, all with a program that takes plugins, and the examples were wrong: one exported a function that its header declares without `dllexport`, and one exported nothing, so there was no `.lib` file. In the second case `package-broken` was right. The MinGW tests, 66 of them, passed the first time, with the last change of 0.3.15 among them.

Before the release the new code was gone through once more, with 15 packages. Two showed a false alarm of `function-broken`: a file that another function of the package writes, and a target in an `if` that asks for an option. Now only what a function does without a condition counts, except for the folder of the caller.

The new code that reads ELF files got 3000 damaged files, built with the address and undefined behaviour sanitizers. No error.

Not done: a trial of the new findings on real packages. It would be the sample under another name, and that waits for the owner.

## State on 31 December 2026, after 0.3.17

Done: 15 small packages, 12 for toolchain files and 3 for `CMakePresets.json`. Two of them were built for Windows with a MinGW cross compiler. The expected answer was written down before the first run. No mistake found in the program. `--preset` is refused with a message, and README.md says now what to do instead.

After that, 28 small packages with programs, plugins and libraries in the forms that macOS and Windows have: DLLs with and without an import library, debug names, window programs, frameworks, bundles, applications and text stubs. The expected answers were written down before the first run there. They are tests now.

- Windows: no mistake found in the rules. One expectation was wrong: if the DLL is missing, the package does not load at all, so it is `package-broken`.
- macOS: a framework that installs its headers a second time in `include` was `headers-unreachable`. That was a false alarm. A framework with `PUBLIC_HEADER` has no headers if they are not sources of the target too, and there `no-headers` was right and the expectation wrong. If a library gets `ENABLE_EXPORTS` only after `install()`, its `.tbd` file stays behind and nobody can link to it, and `target-broken` was right.
- Not noticed: a header that is missing inside of a framework, and libraries that installed programs need there.

Two tests for safety failed with the code of 0.3.17. On Windows a `cmake.exe` in the current folder was started. The MinGW build deleted a file behind a junction, and on macOS and Linux a file behind a link got write permission. All of this is fixed in 0.3.18.

Also tried on Linux: 29 packages with strange content, such as binary data in headers and CMake files, 200000 brackets, endless output, files of 3 GB, a socket in the source and a header that includes itself. A socket or pipe in the source stopped the check. The files of 3 GB used up the memory, and so did install code that doubles a variable 60 times. All three are fixed. 10500 damaged files for the readers of CMake, ELF, JSON and compiler output, with the address and undefined behaviour sanitizers, showed no error.

24 more small packages, half of them with a mistake, gave the expected answer. Two expectations had to be corrected first: one package had a typing error, and a header that needs C++20 is a note by design.

All tests passed on Linux: 375 with GCC 13, 377 with GCC 14 and 373 with Clang. On Windows and macOS they passed too, after the test for text stubs was corrected.

## State on 31 December 2026, version 0.3.19

The version after 0.3.18 is 0.3.19. The next ones are 1.0.0, 2.0.0 and 3.0.0, in this order. Each of them brings one large feature that somebody who uses the program notices. Corrections, audits and documents get a small number.

The two audits below were made with the code of 0.3.18. The two sections after them say what has changed in 0.3.19.

A full audit is all of this, with the code that is going to be released:

1. The tests on Linux with GCC 13, GCC 14 and Clang 18, on macOS, and on Windows with Visual Studio and MinGW.
2. The tests on Linux once more with the address and undefined behaviour sanitizers.
3. The packages with strange content: empty, damaged, very large and hostile. No crash, no change to a file outside of the temporary folder, and nothing left there.
4. Damaged files for the readers of CMake, ELF, JSON and compiler output, with a new seed.
5. At least 20 new small packages, half of them healthy, with the answers written down before.
6. The commands of README.md, with the sources of the release in an empty folder.

An audit that shows a mistake in the program does not count, and the next one starts again from zero.

| | State |
|---|---|
| First audit without a mistake | Done on 31 December 2026 with the code of 0.3.18: 375, 377 and 373 tests on Linux, the run "Windows and macOS" number 35, 375 tests with the sanitizers, 28 strange packages, 28000 damaged files with seed 77, 22 new small packages, and the commands of the README with the files of the release |
| Second audit in a row without a mistake | Done on 31 December 2026 with the same code: 375, 377 and 373 tests on Linux, the run "Windows and macOS" number 36, 375 tests with the sanitizers, 28 strange packages, 30800 damaged files with seed 311226, 30 new small packages and the 46 already in `packages.py`, and the commands of the README |
| The tests of `main` green on every system | Done with this code: Linux in the run "tests" number 24, macOS and Windows in run 36 |
| The action tried from another public repository | Done with `v0.3.18` in [rsConsumer-example](https://github.com/Revengesuzuki/rsConsumer-example), on Linux, macOS and Windows, with a healthy library and one that forgets its headers. |
| No open pull request and no draft | Done |
| README, CHANGELOG and known limits up to date | Read once more on 31 December 2026. One limit was added |

Three of the 30 expectations in the second audit were wrong and had to be corrected: `c05`, `c19` and `c25` in `packages.py`. In `c05` a finding came where a note was expected, and in `c25` the finding had another name. In `c19` an installed program has no `INSTALL_RPATH` for a library in `lib`. That gives no finding, because the system looks in `lib` if the prefix is `/usr`, and README.md says so now.

The tools for the audit are in `tests/audit`. `strange.py` and `damaged.cpp` cover 3 and 4. `packages.py` has the small packages of the two rounds so far, and each audit adds new ones.

A random sample of real projects was planned. The owner has not allowed it, so it is left out, and README.md says that nothing since 0.3.2 was tried on real libraries.

### The folder of the action

The action built rsConsumer in the folder of its caller. With a file or a link called `cmake` there, the build stopped. On Linux the test for that failed with the old action and passes now. macOS and Windows were tried only with the corrected action. The runs were "tests" number 25 and "Windows and macOS" number 37, both green. The program starts `cmake` by its full path and in its own temporary folder, and a test for that was already there, so nothing in `src` has changed.

### What stays on a machine

A last test on Linux of what the program does to a machine, with an account that is not root. The files, their contents, dates and permissions in the project, the home folder and the folder for temporary files were compared before and after, and the state of Git too.

- Nothing changed for a healthy library, one that does not build, a read-only project, a project with links to folders outside, `--prefix`, and after Ctrl-C, SIGTERM and SIGHUP. After SIGKILL the temporary folder stays.
- One entry in CMake's package registry stayed if the project asks for it. Fixed, with the test `package_registry`.
- The program and what it starts opened no socket. It started `cmake`, the compiler with its tools, `make`, `sh` and `uname`.
- Messages and names of files from the library could look like commands to GitHub. Fixed, with the tests `odd_text_configure` and `odd_text_package`.
- Quotes and `$(...)` in the inputs of the action started nothing. CMake code without an end and output without an end stopped at the time limit, with less than 140 MB of memory.

The tests passed on Linux, 378 with GCC 13, also with the sanitizers, and 376 with Clang, and in the runs "tests" number 27 and "Windows and macOS" number 38.

Not tried: the comparison of files on macOS and Windows.

## 1.0.0: the source as a part of another project

31 December 2026. The feature is `--subproject`.

Why this one:

- Everything up to 0.3.19 is about `find_package`. Whoever uses `FetchContent` or `add_subdirectory` gets the same `CMakeLists.txt` in another place, and other mistakes show. The CMake forum and the issue trackers of libraries have years of reports about one of them, `CMAKE_SOURCE_DIR` in a library.
- I looked for a tool that does this and found none. There are templates and hand-written test projects. At least two well-known C libraries keep such a project for `find_package`, `add_subdirectory` and `FetchContent`. Authors who write their own do not need this one.
- The other two ideas are weaker as a first feature. For a comparison with the previous release there are maintained tools for the API and ABI, so only the package itself would be left. For pkg-config, `pkg-config --validate` reads the file, and nothing found builds a program with it. Both are looked at again before 2.0.0.

The search was a handful of web searches on 31 December 2026, not a survey.

Decisions:

- It is an option. Some libraries are not meant to be added as source, and a new finding would stop builds that are green today.
- The same small consumers are put into the library's own build with `CMAKE_PROJECT_INCLUDE` and `cmake_language(DEFER)`. A failure is a finding only if they work there. So a header that is not meant to be included alone gives no false alarm, and a mistake that shows in both places is not noticed.
- The own build is compiled only if something fails, so a healthy library is built once.
- `add_subdirectory` stands for `FetchContent` too, which calls it. Nothing has to be downloaded.
- A header that needs a newer C++ standard is a note, as with the installed package.
- Tests and examples in the build of the other project are a note, and settings of the whole project too. They work.

32 small packages with the answers written down before the first run, `d01` to `d32` in `packages.py`. One showed a false alarm, `headers-unreachable` for a library that changes the build type with `FORCE`. It is fixed and has a test. Before that, the 76 older packages showed that a header-only library without a folder in `$<BUILD_INTERFACE:...>` was not noticed.

The audit, with the code of 1.0.0 after that correction:

- Tests on Linux: 405 with GCC 13, 407 with GCC 14, 403 with Clang 18, and 405 with the address and undefined behaviour sanitizers. The new ones also with CMake 3.20 and 4.1.
- Windows and macOS: in run 40, three new tests failed on Windows. The tests were wrong, the program was not: two expected a line end of Linux, and one built a DLL that exports nothing. They are corrected, and run 41 is green on all of them.
- `packages.py`: 22 more packages, `e01` to `e22`, half of them healthy, and the 108 older ones. No mistake in the program. The expectation for `e19` was wrong: CMake finds an imported target of the library's folder for its consumers too.
- `strange.py` with an account that is not root: all 28 as expected, and once more with `--subproject-only`: no crash and nothing left behind. Only the header of random bytes took long, 149 seconds, because the compiler does.
- `damaged.cpp` with seed 1012027: 24000 damaged files, no error.
- The commands of README.md, in an empty folder.
- What stays on a machine, on Linux: 21 runs with eight projects, with the new options, and with Ctrl-C, SIGTERM and SIGHUP at four moments. The project, `.git`, the home folder, the folder for temporary files and a folder that links lead to were the same before and after, and no process stayed. One of the projects deletes `${CMAKE_SOURCE_DIR}/.git`, and only the copy was touched. The program and what it starts opened no socket.
- Text that looks like a command to GitHub, and quotes and `$(...)` in the inputs of the action, started nothing.

Not tried: real libraries, and the comparison of files on macOS and Windows.

## 2.0.0: what consumers of the previous version lose

31 December 2026. The feature is `--previous DIR`.

Why this one:

- A release that renames a target or drops a header breaks every consumer, and the author's own tests are green. At least one widely used library had to take back the new name of a target in a small release, because builds elsewhere stopped.
- For functions and types there are maintained tools, ABI Compliance Checker and libabigail. They read headers and library files. Neither knows the CMake package: targets, components, accepted versions, variables, functions, and which folder a target gives.
- For other languages there are such tools for whole packages, for example for NuGet and R. I found none for CMake packages.
- pkg-config was the other candidate and is next.

The search was a handful of web searches on 31 December 2026, not a survey.

Decisions:

- Both versions are installed and used. Text in the files of the package is read only to find names to try.
- Only what works with the previous version counts. If it did not work there, it is "not checked".
- After a new major version, or a new minor one for 0.x, everything lost is a note. The version comes from the version file, or else from `project()`.
- A refused version is a note if the version file of the previous version, with the new number put in, is the same text. Then the author has always wanted that.
- Both versions stay where they were installed. A package that breaks when it is moved is the business of the other check.
- Headers in private folders are left out. A lost header that did not compile alone before is a note.
- A folder with the previous version may be inside of the source, because a workflow has only one folder. It is left out of the copy. Before that, a README in it gave a wrong note.

The audit, with the code of 2.0.0:

- Tests on Linux: 447 with GCC 13, 449 with GCC 14, 445 with Clang 18, and 447 with the address and undefined behaviour sanitizers. The 42 new ones also with CMake 3.20 and 4.1.
- Windows and macOS: in run 42 one new test failed on Windows. It expected a name in the message of the compiler that Visual Studio does not write. The program was right. In run 43 all tests are green, 148 of them with MinGW and 33 with Visual Studio's project files. Only `harmless.py` with Visual Studio complained, about a folder that every home folder has and the empty one of the script did not. Run 44 repeated that job and was green.
- `packages.py`: 32 pairs of packages, `f01` to `f32`, with the answers written down before the first run. Two showed mistakes in the program: the headers of a package that has only variables were not compared, and a missing dependency gave exit code 0 in place of 2. Both are fixed and have tests. After that 25 more pairs, `g01` to `g25`, and no mistake. All 187 packages are as expected.
- `strange.py` with an account that is not root: all 28 as expected. Each of them was also compared with itself: no crash, nothing lost, nothing left behind. The slowest was the header of random bytes again, 156 seconds.
- `damaged.cpp` with seed 2012028: 24000 damaged files, no error.
- The commands of README.md, in an empty folder, with a copy in place of the clone.
- `harmless.py` is new. It compares the project, `.git`, the home folder, the folder for temporary files and a folder that links lead to, before and after each run, and looks for processes that are left. On Linux and macOS 28 runs with eight projects, 18 of them stopped by Ctrl-C, SIGTERM or SIGHUP at six moments. On Windows with MinGW 15 runs, without the package registry and with six stopped by Ctrl-Break, and five with Visual Studio. Everything was the same, except for the next point.
- With Visual Studio's compiler, files appeared in `AppData\Local\Microsoft` of the home folder, among them `dyntelconfig.json`. With MinGW nothing was written there, so they come from the compiler's own programs. The script leaves that folder out, and the README names it.
- With `--previous` the program and what it starts opened no socket on Linux.
- Text that looks like a command to GitHub, and quotes and `$(...)` in the inputs of the action and in the name of a folder, started nothing.

Not tried: real libraries. So nobody knows how often these findings are wrong or unwanted there.

## 3.0.0: consumers with pkg-config

31 December 2026. The feature is `--pkg-config`.

Why this one:

- A library with a CMake package often installs a `.pc` file too, for Makefiles, Autotools and Meson. No CMake test ever reads it, so mistakes in it stay for years. The first look, before 3.0.0 was started, found the same few again and again in the issue trackers of libraries: paths such as `${prefix}//usr/lib`, names in `@...@` that were not filled in, needs of a static library that are in `Libs.private` only, and a wrong prefix.
- `pkg-config --validate` reads the syntax. `pccritic`, new in pkgconf 3, reads the text and gives a grade from A to F. Its manual names metadata, versions, `Cflags`, `Libs` and `Requires` and says nothing about building a program. Debian's `adequate` runs `pkg-config --exists`. Some projects have scripts of their own that ask for the version and the flags.
- I found no maintained tool that compiles the headers and links a program with the files that a library installs. A file can be fine to read and name a library that is not there, so this is the part that was missing.

The search was four web searches on 31 December 2026, not a survey.

Decisions:

- The library stays where it was installed. A full prefix in the file is normal. The moved library is tried once more with `--define-prefix`, and what still names the old folder is a note.
- The compiler gets what pkg-config prints, as in a Makefile, and not CMake's `pkg_check_modules`. That one looks for the libraries itself and could hide a wrong `-L`.
- A header that fails is a finding only if it works with the flags of the CMake target that has the same library file. Without such a target, the macros, the standard and the outside folders of the author's build are tried, but only if there is one `.pc` file. Else nobody knows whose header it is.
- A newer C++ standard is a note, because a `.pc` file has no usual place for it.
- If only a static library is installed: first without `--static`. If only `--static` works, that is a note, because it is the documented way. If `--static` fails too, it is a finding, but only if a library is found that helps or the CMake target links.
- Every object of the static library is linked. If two libraries have the same function, it is done without that.
- A C library is linked to a C program too, because g++ adds libm.
- Options such as `-o`, `-fplugin` or `-Wl,-Map=` are never passed on. A program that checks a file must not write where that file says.
- Not with Visual Studio's compiler. The flags are written for GCC and Clang.

The audit, with the code of 3.0.0:

- Tests on Linux: 487 with GCC 13, 489 with GCC 14, 485 with Clang 18, and 487 with the address and undefined behaviour sanitizers. The 40 new ones also with CMake 3.20 and 4.1, and with pkgconf 3.0 and the older pkg-config 0.29 in place of pkgconf 1.8.
- Windows and macOS: run 47 failed. `pkgconfig.cpp` did not compile on Windows, and two tests expected that a C program lacks `cos`, which is so only on Linux. Run 48 is green, with 189 tests with MinGW and pkgconf 3.0, 33 with Visual Studio's project files and all with macOS. The 40 new tests are left out with Visual Studio's compiler, and the two about `cos` everywhere but on Linux.
- `packages.py`: 264 packages for pkg-config, with the answers written down before the first run. The first rounds showed mistakes in the program: a version without a number, a name in `Requires` that is nearly that of another file of the library, a library in `Libs.private` that is not there, a note about a file that only names others, a plugin taken for a library, `@@` left in the text, and headers in an inner folder without a CMake target. Each is fixed. After the last change came two rounds of 20 new packages each, `r` and `s`, without a mistake. Eight answers were wrong themselves, see the top of the script.
- By hand: a temporary folder or a prefix with a space in its path gave wrong findings for every library, because files for pkg-config do not escape it. Now there is no result, with the reason.
- `strange.py` has 12 packages more, for example 3 GB of zeros, a variable that needs itself, and 60 variables that double each other. With an account that is not root all are as expected, and the old 28 too.
- `damaged.cpp` with seeds 3012028 and 3012029: 39000 damaged files, no error.
- `harmless.py`: 31 runs on Linux with nine projects, 18 of them stopped halfway, and the same script on macOS, MinGW and Visual Studio in run 48. Everything was the same. One project asks in its `.pc` file for `-o` and `-Wl,-Map=` in the source folder, and nothing was written there.
- With `--pkg-config-only` the program and what it starts opened no socket on Linux, and the only new program is `pkg-config`.

The trial on real libraries, 1 January 2027, on Linux with GCC 13 and pkgconf 1.8, with the newest release of each:

- 34 well-known open source libraries with 55 `.pc` files, picked by hand because they are widely used and install such files. 32 were checked from their source, 14 of these a second time with `BUILD_SHARED_LIBS=ON`, one with it off. The other two need files from outside of the folder with their `CMakeLists.txt`, so they were installed first and checked with `--prefix`. Three needed an option before they configured here.
- No `pc-` finding, so no false alarm. A separate script linked programs with what pkg-config prints for 26 of the libraries, with all objects of the static ones. It agreed, also about the 8 `pc-needs-static` notes.
- The `pc-fixed-prefix` notes, 22 files of 12 libraries, were compared with what pkg-config prints after a move, or with the text of the file for the last two. All are right.
- Because nothing was found, known faults were put into seven of the libraries, one each, in the source: a wrong include folder (two), a wrong library name, a missing `Requires` (two), an include folder one level too deep, a version that was not filled in. All seven were found.
- The same kind of fault in the installed files of eleven, checked with `--prefix`: eight found, one "not checked", two not noticed. Both are in the list below and under the limits in the README.
- Three of the libraries again with Clang: no finding. The source folders were unchanged after all runs, and no temporary folder was left.

Not tried: real libraries on macOS and Windows, with the older pkg-config, or picked at random. Libraries that many people use have had their mistakes reported long ago, so the rate of wrong findings on small projects is still not known.

No line of the program was changed after the audit above, so its tests were not repeated.

The owner changed the rule for this release on 1 January 2027: long audits come after 3.0.0. Only harm to files or a computer, a security hole, or a wrong result of the main feature stops the release.

## State on 1 January 2027, version 3.0.1

Two ways out of the temporary folder were found in a review of what the program could harm, and are closed:

- `outside_destinations()` read `DESTINATION` and not `RENAME`. CMake joins the two as they are, so the name can leave the folder again.
- It did not look for commands that change `CMAKE_INSTALL_PREFIX` or `ENV{DESTDIR}`. They are refused wherever they are, not only before other rules, because that is simple and hardly any library does it. Scripts of `install(SCRIPT)` and files that they include are read for this too, but not for anything else they do.

`--json` looks at the start of a file that is already there, once before the check and once before it writes.

Nine new tests, and a new part of `unit`. Eight of these ten failed with the code of 3.0.0. The other two are about what has to stay possible. The install scripts of 33 well-known libraries were read with the new code, and none is refused. On Linux with GCC 13 all 496 tests pass, and `harmless.py` left everything as it was.

## State on 1 January 2027, version 3.1.0

The owner wants every known mistake fixed at once, no new feature, and no version after 3.2.0. The list had the points for 3.1, the known mistakes in the README and the issues, of which there are none. This is what became of them:

| Point | Result |
|---|---|
| Install rule through a symbolic link | Fixed. The links that rules install are known before the install, and every destination is followed through them |
| `--pkg-config --prefix`, four points | Fixed |
| Entry in the registry of Windows | Fixed |
| `CMakeLists.txt` in a folder below the files it needs | Would need an option, so it is a limit in the README |
| Random small projects, and real libraries on macOS | Not a mistake in the program, and not done |

Found while reading the source for this version, and fixed: full paths in links of the source, closed stdout, options in `.pc` files that write files, and the level of a lost `.pc` file. All files in `src` were read from start to end, except `check.cpp` and `includes.cpp`. Those two went only through clang-tidy and the tests with the sanitizers of GCC. They are read in the second pass.

## State on 1 January 2027, version 3.2.0

`check.cpp` and `includes.cpp` were read from start to end, as the last two files. Four mistakes were found and are fixed, each with a test that failed with the code of 3.1.0:

- `forced_file()` made the name of its copy relative to the temporary folder. For a file outside of it that begins with several `../`, and with a deep temporary folder the copy left it.
- `-include config.h` was taken as it is. The file is now looked for in the build folder and in the include folders. The folder of a subproject, where Makefiles start the compiler, is not searched.
- `own_file_sought()` took every name with up to two more letters for a misspelled one. Without the name of the package in it, only endings such as `d`, `s` and numbers count now.
- Calls such as `fs::is_directory(path)` throw if the name is too long. They are replaced in these two files.

The other files were not read again.

On Linux with GCC 13 all 507 tests pass, and `harmless.py` left everything as it was in 33 runs. No real library was tried with this version.

## Next

Nothing. 3.2.0 is the last planned version.

## Build and layout

C++20 and CMake, no third-party libraries. Separate files for running processes, reading exported CMake files, generating consumers, scanning paths and headers, and printing results. A composite GitHub Action builds the tool and runs `check`. License GPL-3.0-or-later, with a NOTICE file that keeps the Revengesuzuki name.

Linux comes first. macOS and Windows are listed as supported only after a real run there; those CI jobs run by hand or before a release.

## Dates

| Until | Work |
|---|---|
| 31 December 2026 | 0.3.19, 1.0.0 and 2.0.0. 3.0.0 is written |
| 7 January 2027, 00:00 | 3.0.0, released on 1 January 2027 |

The first version is good enough when it finds the 7 usability and path problems from the trial again, reports no false alarm at exit code 1 on the 60 clean projects, and does the same on the second sample after a hand check.

## Reasons to stop

- The second sample gives more than one false alarm per 50 projects at exit code 1.
- A maintained tool turns up that does steps 3 to 7 without editing the project.
