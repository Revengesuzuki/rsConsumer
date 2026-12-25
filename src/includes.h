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

// The -I, -isystem and -iquote folders of a compile command.
std::vector<fs::path> include_dirs(const std::vector<std::string>& command);

// Follows the #include lines of the installed headers. A header that asks for
// a file the author has but did not install is reported once the compiler
// confirms it.
void check_includes(const Workspace& ws, const CompileCommands& commands, Report& report);

// Compiles every public installed header alone.
void check_headers_alone(const Workspace& ws, const CompileCommands& commands, Report& report);

// Folders such as detail/ and impl/, which users are not meant to include.
bool private_header(const fs::path& relative);
bool third_party(const fs::path& relative);
