// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <set>

#include "author.h"
#include "cmake_files.h"

struct ProbedTarget {
  std::string name;
  std::string type;                       // STATIC_LIBRARY and so on
  std::vector<std::string> include_dirs;  // as written in the package
  std::vector<std::string> links;
  std::vector<std::string> link_dirs;
  std::vector<std::string> languages;  // that the linker has to know about, as CMake exports them
  std::vector<std::string> files;  // the library, one for each configuration
  std::vector<std::string> link_items;  // links without generator expressions, if a file is among them
  bool takes_plugins = false;  // a program with ENABLE_EXPORTS, others can link to it
  std::vector<std::string> named_files;  // libraries of the prefix that links names by path, or with -L and -l
};

struct Probe {
  RunResult run;
  bool found = false;       // the package was loaded from our prefix
  fs::path config;          // the file CMake took, below the prefix
  std::string version;      // what its version file says, or "unknown"
  std::vector<ProbedTarget> targets;
  // Foo_INCLUDE_DIRS and the like, for old style packages, and their folders.
  std::vector<std::pair<std::string, std::vector<std::string>>> include_variables;
  std::vector<std::string> library_variables;  // the names of Foo_LIBRARIES and the like that are set
};

struct TargetBuild {
  RunResult run;
  std::vector<std::string> compile_command;  // empty if configure failed
};

// A project that has more of its own than the small ones.
struct OtherProject {
  RunResult run;
  // Targets that give a C file to their consumers, and that file.
  std::vector<std::pair<std::string, std::string>> sources;
  // Settings of the project that find_package has changed: name, before and after.
  std::vector<std::array<std::string, 3>> changes;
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

  // find_package and more commands. Nothing is built.
  RunResult ask(const PackageConfig& pkg, const std::string& more);

  // Only configures the text. It is told which package is meant.
  RunResult ask_plainly(const PackageConfig& pkg, const std::string& text);

  // find_package in a project that enables only C++, unless with_c is true. With
  // settings it also asks for a C++ standard and has folders of its own. With twice
  // it ends with a second find_package.
  OtherProject other_project(const PackageConfig& pkg, const std::vector<std::string>& targets, bool hint, bool with_c, bool settings, bool twice);

  // The commands CMake ran while it loaded the package: file and line.
  std::set<std::pair<std::string, int>> executed(const PackageConfig& pkg, bool hint);

  // Targets or files. The executable links every object of them, needed or not.
  using Whole = std::vector<std::string>;

  // One executable per target, all in one project. whole is empty or has an entry
  // for each of them. extra are more things to link to.
  std::vector<TargetBuild> build(const PackageConfig& pkg, const std::vector<std::string>& targets, bool hint,
                                 const std::vector<Whole>& whole = {}, const std::vector<std::string>& extra = {},
                                 const std::string& after_find = {});

  // One program that uses nothing, with the settings of every consumer.
  TargetBuild empty_program(bool in_c);
  // What CMake gives the linker for each program, from the options or the toolchain.
  std::string linker_flags() const;

  // The same for one target and a C program. Its linker does not add the C++
  // runtime and libm by itself, unless the target says that C++ is in it.
  TargetBuild build_c(const PackageConfig& pkg, const std::string& target, bool hint, const Whole& whole);

  // Links every object of some of the named files, which stay at their place
  // between the others that the target names. One file can be left out.
  RunResult build_in_place(const PackageConfig& pkg, const ProbedTarget& target, Whole files, bool hint, const std::string& without = {});

  // The same for one target, but the consumer also looks for everything that the
  // CMake files of the package look for, under a condition or not.
  LookupBuild build_with_lookups(const PackageConfig& pkg, const std::string& target, bool hint, const std::vector<std::string>& missing);

 private:
  fs::path new_project(const std::string& cmake, size_t sources);
  void write_project(const fs::path& dir, const std::string& cmake, size_t sources) const;
  std::vector<std::string> settings() const;
  std::string toolchain_text() const;
  std::string full_paths(const std::string& value) const;
  void start_from_empty_project(const fs::path& dir);
  RunResult configure(const fs::path& dir, const PackageConfig* pkg, bool hint, const std::vector<std::string>& more = {});
  std::string find_line(const PackageConfig& pkg) const;
  void find_named_files(const PackageConfig& pkg, bool hint, const std::vector<std::string>& more, std::vector<ProbedTarget>& targets);
  std::string traced_targets(const PackageConfig& pkg, bool hint, std::vector<std::string> more);

  const std::vector<std::string>& msbuild_include_dirs();

  const Options& opt_;
  const Workspace& ws_;
  int count_ = 0;
  bool several_configs_ = false;
  bool program_in_c_ = false;
  bool asked_msbuild_ = false;
  std::vector<std::string> msbuild_dirs_;
};
