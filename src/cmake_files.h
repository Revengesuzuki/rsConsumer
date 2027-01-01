// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>

#include "text.h"

struct CMakeCommand {
  std::string name;  // lower case
  std::vector<std::string> args;
  int line = 0;
};

// Reads commands without evaluating them. Variables stay as ${NAME}.
std::vector<CMakeCommand> parse_cmake(std::string_view text);

// The text without its comments. Lines keep their numbers.
std::string cmake_code(std::string_view text);

struct ExportedTarget {
  std::string name;
  fs::path file;
  int line = 0;
  // What it gives to those that link to it, as far as that can be told without
  // running CMake. A macro that depends on something is taken as given.
  std::vector<std::string> include_dirs, definitions, features;
  std::vector<std::string> links, linker_only;  // the second are private libraries of a static one
};

// Targets that the .cmake files below prefix define with add_library(... IMPORTED),
// or programs with add_executable.
std::vector<ExportedTarget> exported_targets(const fs::path& prefix, std::string_view command = "add_library");

struct PackageConfig {
  std::string name;
  fs::path file;
  bool components = true;  // false if it refuses to be asked for components
  // If the package gives only variables such as Foo_LIBRARIES, a target of this
  // name is made of them.
  std::string target_of_variables{};
  std::string version{};  // to ask for, usually none
  std::string ask{};  // the only component to ask for, instead of those that the user has named
};

// FooConfig.cmake and foo-config.cmake files below prefix.
std::vector<PackageConfig> package_configs(const fs::path& prefix);

// Destinations in the generated cmake_install.cmake scripts that are outside
// prefix, or that cannot be read without running the script, and commands that
// send every rule after them somewhere else.
std::vector<std::string> outside_destinations(const fs::path& build, const fs::path& prefix);

// The components that cmake --install leaves out, because their install rules say
// EXCLUDE_FROM_ALL, with the files and folders that they would install.
std::map<std::string, std::vector<std::string>> left_out_components(const fs::path& build);

// The value of a cache variable, or an empty string.
std::string cache_value(const fs::path& build, std::string_view name);

// True for Visual Studio, Ninja Multi-Config and other generators that make one
// build folder for several configurations.
bool several_configs(const fs::path& build);

// Cache options with INSTALL in the name that are switched off.
std::vector<std::string> disabled_install_options(const fs::path& build);
