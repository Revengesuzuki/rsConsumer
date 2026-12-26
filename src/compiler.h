// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "author.h"
#include "run.h"

// Runs the consumer's compiler on one installed header, with the flags of
// compile_flags(). Knows the options of GCC and Clang and those of MSVC.
struct Compiler {
  const Workspace& ws;

  RunResult preprocess(const std::vector<std::string>& command, const fs::path& header) const;
  // lang is "c++" or "c".
  RunResult compile(const std::vector<std::string>& command, const fs::path& header, const char* lang) const;
  // The folders that are searched without any option.
  std::vector<fs::path> system_dirs(const std::vector<std::string>& command) const;
};

// The first line with an error, or an empty string.
std::string first_error(const std::string& output);

// True if the first error is an #error line of the header.
bool stops_itself(const std::string& output);

struct MissingFile {
  std::string name;
  std::string line;  // the compiler's message
  fs::path from;     // the header that asked for it
  int number = 0;    // and the line in it
};
// Reads the first error in the compiler's output. Empty if it is another error.
MissingFile missing_file(const std::string& output);
