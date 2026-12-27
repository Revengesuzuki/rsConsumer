// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "text.h"

// What the loader of Linux and similar systems reads in a program or library.
struct ElfFile {
  bool program = false;  // and not a library or plugin
  bool old_rpath = false;  // DT_RPATH, which also counts for the libraries it loads
  std::vector<std::string> needed;
  std::vector<std::string> search;  // RUNPATH or RPATH as written, for example $ORIGIN/../lib
};

// Nothing for other files, object files and files of big-endian systems.
std::optional<ElfFile> read_elf(const fs::path& p);
