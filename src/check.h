// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>

#include "author.h"
#include "report.h"

// Runs the whole check, twice if both a shared and a static build are wanted.
std::vector<Report> check(const Options& opt);

// Looks for paths of the author's machine in installed text files.
// reached says if CMake runs the command at this line of an installed file.
void check_leaked_paths(const Workspace& ws, const std::function<bool(const fs::path&, int)>& reached, Report& report);

// Names from "contains: Foo::bar but the target was not found" and from
// 'Target "Foo::bar" not found.'
std::vector<std::string> targets_not_found(const std::string& cmake_output);

// Names the linker could not resolve.
std::vector<std::string> undefined_symbols(const std::string& linker_output);

// The static libraries whose objects need the symbol, if the linker names them.
std::vector<std::string> archives_that_need(const std::string& linker_output, const std::string& symbol);

// Libraries, as names or files, that the linker or the build tool looked for in
// vain.
std::vector<std::string> missing_libraries(const std::string& output);

// "libb.so.1, needed by <folder>/liba.so, not found", as GNU's linker says it.
struct NeededLibrary {
  std::string name, by, line;
};
std::vector<NeededLibrary> needed_libraries(const std::string& linker_output);

// The first error in a CMake or compiler log, without blank lines.
std::vector<std::string> error_lines(const Workspace& ws, const RunResult& r, size_t limit = 8);

// Packages CMake says it could not find while loading pkg, or not in the wanted
// version.
std::vector<std::string> packages_not_found(const std::string& output, const std::string& pkg);

// The packages that a config file always looks for. Those inside of an if() may
// belong to something that is off. With gave_up, also those that it looks for
// with QUIET and gives up without.
std::vector<std::string> packages_asked_for(const fs::path& config, bool gave_up);
