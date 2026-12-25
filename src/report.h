// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <iosfwd>

#include "text.h"

enum class Level {
  Error,      // a consumer cannot use this, exit code 1
  Note,       // true, but not worth failing a build
  Unchecked,  // could not be tried here
};

struct Finding {
  Level level;
  std::string kind;
  std::string subject;
  std::string message;
  std::vector<std::string> evidence;
};

struct Report {
  std::vector<std::string> usable;    // "Foo::foo (package Foo)"
  std::vector<std::string> unusable;
  size_t headers_scanned = 0;
  std::vector<Finding> findings;

  void add(Finding f);  // drops exact repeats
  size_t count(Level level) const;
  int exit_code() const;
};

void print_report(std::ostream& out, const Report& r);
