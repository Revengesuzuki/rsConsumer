// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <memory>

#include "author.h"
#include "report.h"

// One file for pkg-config, read as text and not evaluated.
struct PcFile {
  std::map<std::string, std::string> variables;  // the names are as written
  std::map<std::string, std::string> fields;     // the names are in lower case
  std::vector<std::string> undefined;            // used before a line sets them
};
PcFile parse_pc(std::string_view text);

// What pkg-config prints, as far as folders and libraries are concerned.
struct PcFlags {
  std::vector<std::string> all;
  std::vector<std::string> include_dirs, library_dirs, libraries;  // libraries without the -l
};
PcFlags read_pc_flags(const std::string& output);

// The first option that lets a compiler or linker write to a place of its choice,
// or start something else. No program needs these from a library, and
// rsconsumer passes on none of them. Empty if there is none.
std::string unsafe_option(const PcFlags& flags);

// What a CMake file has left in the text and no compiler understands, such as
// @NAME@, a generator expression, a list with semicolons or the name of a target.
// Empty if there is nothing.
std::string left_unfilled(const std::string& field, const std::string& value);

// Uses the installed library as Makefiles and other build systems do, with what
// pkg-config says about it. now is the installed library. If it is null, it is
// made and stays for the next check.
Report check_pkg_config(const Options& opt, std::unique_ptr<Workspace>& now);
