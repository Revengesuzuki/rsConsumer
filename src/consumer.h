// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <set>

#include "author.h"
#include "cmake_files.h"

struct ProbedTarget {
  std::string name;
  std::string type;                       // STATIC_LIBRARY and so on
  std::vector<std::string> include_dirs;  // as written in the package
  std::vector<std::string> links;
  std::vector<std::string> files;  // the library, one for each configuration
};

struct Probe {
  RunResult run;
  bool found = false;       // the package was loaded from our prefix
  fs::path config;          // the file CMake took, below the prefix
  std::vector<ProbedTarget> targets;
  // Foo_INCLUDE_DIRS and the like, for old style packages, and their folders.
  std::vector<std::pair<std::string, std::vector<std::string>>> include_variables;
};

struct TargetBuild {
  RunResult run;
  std::vector<std::string> compile_command;  // empty if configure failed
};

struct LookupBuild {
  bool tried = false;  // false if the package looks for nothing
  TargetBuild build;
  std::vector<std::string> absent;  // packages that are not on this machine
};

// Writes and builds small projects that use the installed package.
class ConsumerLab {
 public:
  ConsumerLab(const Options& opt, const Workspace& ws) : opt_(opt), ws_(ws) {}

  // find_package only. With hint, Foo_DIR points straight at the config file.
  // With search, find_package looks there and not in the prefix.
  Probe probe(const PackageConfig& pkg, const std::vector<std::string>& names, bool hint, const fs::path& search = {});

  // The commands CMake ran while it loaded the package: file and line.
  std::set<std::pair<std::string, int>> executed(const PackageConfig& pkg, bool hint);

  // One executable per target, all in one project. With whole, the executable
  // links every object of a static library, needed or not, and those of whole_too.
  std::vector<TargetBuild> build(const PackageConfig& pkg, const std::vector<std::string>& targets, bool hint,
                                 bool whole = false, const std::vector<std::string>& extra = {},
                                 const std::vector<std::string>& whole_too = {}, const std::string& after_find = {});

  // The same for one target, but the consumer also looks for everything that the
  // CMake files of the package look for, under a condition or not.
  LookupBuild build_with_lookups(const PackageConfig& pkg, const std::string& target, bool hint, const std::vector<std::string>& missing);

 private:
  fs::path new_project(const std::string& cmake, size_t sources);
  static void write_project(const fs::path& dir, const std::string& cmake, size_t sources);
  std::vector<std::string> settings() const;
  std::string full_paths(const std::string& value) const;
  void start_from_empty_project(const fs::path& dir);
  RunResult configure(const fs::path& dir, const PackageConfig* pkg, bool hint, const std::vector<std::string>& more = {});
  std::string find_line(const PackageConfig& pkg) const;
  std::string traced_targets(const PackageConfig& pkg, bool hint, std::vector<std::string> more);

  const std::vector<std::string>& msbuild_include_dirs();

  const Options& opt_;
  const Workspace& ws_;
  int count_ = 0;
  bool several_configs_ = false;
  bool asked_msbuild_ = false;
  std::vector<std::string> msbuild_dirs_;
};
