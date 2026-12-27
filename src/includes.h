// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "compiler.h"
#include "header_files.h"
#include "report.h"

// Targets by the name behind the ::, in lower case. untried has those that no
// consumer here got and that link to something which nobody else links to. They
// may give their consumers one more folder with headers.
struct TargetNames {
  std::set<std::string> tried, untried;
};

// Follows the #include lines of the installed headers. A header that asks for
// a file the author has but did not install is reported once the compiler
// confirms it. libraries has the names of those that consumers could link
// to, or is null if that is all of them. The others show nothing about what the
// package gives to consumers.
void check_includes(const Workspace& ws, const CompileCommands& commands, const std::set<std::string>* libraries, const TargetNames& names, Report& report);

// Headers of one target that include a header from a folder which only another
// target gives. Takes the commands of targets that were tried.
void check_other_targets_headers(const Workspace& ws, const CompileCommands& commands, Report& report);

// Compiles the headers users start from, with the flags a consumer gets. If one
// fails and the author's own -std and -D flags fix it, the package forgot them.
// Returns the sets of flags that it reported.
// c_commands are those of C programs that use a C library. Its headers have to
// compile as C too.
std::vector<std::vector<std::string>> check_author_flags(const Workspace& ws, const CompileCommands& commands, const CompileCommands& c_commands, Report& report);

// Headers that the README or the examples include, and consumers do not get.
void check_documented_headers(const Workspace& ws, const CompileCommands& commands, Report& report);

// The bare name in a linker message: foo for "int a::foo<int>(char)".
std::string plain_name(const std::string& symbol);

// The outermost namespace or class of a symbol, or an empty string.
std::string outer_scope(const std::string& symbol);

// True if an installed header mentions the function or variable.
bool named_in_headers(const Workspace& ws, const CompileCommands& commands, const std::string& symbol);

// A library that installs no header at all, although the source has public ones.
bool check_no_headers(const Workspace& ws, Report& report);

// Source folders where nearly every header was installed, but not all.
void check_left_behind(const Workspace& ws, const CompileCommands& commands, Report& report);

// Installed headers that consumers cannot include, or only by a path with a
// version that the source does not have.
void check_unreachable_headers(const Workspace& ws, const CompileCommands& commands, const std::vector<fs::path>& installed, Report& report);

// Compiles every public installed header alone. Those that need only one of the
// explained sets of flags are not reported again. If packages has names, only
// headers with such a name, or in a folder with it, surely belong to them.
void check_headers_alone(const Workspace& ws, const CompileCommands& commands, const CompileCommands& c_commands, const std::vector<std::vector<std::string>>& explained,
                         const std::vector<std::string>& packages, Report& report);
