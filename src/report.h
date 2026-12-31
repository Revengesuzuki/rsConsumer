// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <iosfwd>
#include <set>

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
  std::string build;    // "static" or "shared" when both are tried
  std::string stopped;  // why there is no result
  bool compared = false;              // something of the previous version was tried
  std::vector<std::string> versions;  // "toy: 1.2.0 before, 1.3.0 now"
  std::set<std::string> types;        // STATIC_LIBRARY and so on
  std::vector<std::string> usable;    // "Foo::foo (package Foo)"
  std::vector<std::string> unusable;
  size_t headers_scanned = 0;
  std::vector<Finding> findings;

  void add(Finding f);  // drops exact repeats
  size_t count(Level level) const;
  int exit_code() const;
};

// 1 if any report has findings, else 2 if any has no result.
int exit_code(const std::vector<Report>& reports);

void print_report(std::ostream& out, const Report& r);
void print_json(std::ostream& out, const std::vector<Report>& reports);
// Lines that GitHub shows as annotations on the run.
void print_annotations(std::ostream& out, const std::vector<Report>& reports);
