// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "author.h"
#include "report.h"

// Compiler and flags of consumers that built, with paths into the current prefix.
using CompileCommands = std::vector<std::vector<std::string>>;

struct IncludeLine {
  std::string name;
  bool quoted = false;
  int line = 0;
};
std::vector<IncludeLine> include_lines(std::string_view text);

// Drops -c, -o and the source file, which has to be the last argument.
std::vector<std::string> compile_flags(const std::vector<std::string>& command);

// False for cl and clang-cl, which take other options.
bool gcc_style(const std::vector<std::string>& command);

// The -I, -isystem and -iquote folders of a compile command.
std::vector<fs::path> include_dirs(const std::vector<std::string>& command);

// Follows the #include lines of the installed headers. A header that asks for
// a file the author has but did not install is reported once the compiler
// confirms it.
void check_includes(const Workspace& ws, const CompileCommands& commands, Report& report);

// Compiles the headers users start from, with the flags a consumer gets. If one
// fails and the author's own -std and -D flags fix it, the package forgot them.
void check_author_flags(const Workspace& ws, const CompileCommands& commands, Report& report);

// Headers that the README or the examples include, and consumers do not get.
void check_documented_headers(const Workspace& ws, const CompileCommands& commands, Report& report);

// The bare name in a linker message: foo for "int a::foo<int>(char)".
std::string plain_name(const std::string& symbol);

// True if an installed header mentions the function or variable.
bool named_in_headers(const Workspace& ws, const std::string& symbol);

// A library that installs no header at all, although the source has public ones.
bool check_no_headers(const Workspace& ws, Report& report);

// Source folders where nearly every header was installed, but not all.
void check_left_behind(const Workspace& ws, const CompileCommands& commands, Report& report);

// Compiles every public installed header alone.
void check_headers_alone(const Workspace& ws, const CompileCommands& commands, Report& report);

// Folders such as detail/ and names such as foo_internal.h, which users are not
// meant to include.
bool private_header(const fs::path& relative);
bool third_party(const fs::path& relative);
