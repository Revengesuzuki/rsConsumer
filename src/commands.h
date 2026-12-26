// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

// How a build folder compiles its files: compiler, options and the source
// file, which is the last argument. Reads compile_commands.json, or the project
// files if CMake wrote them for Visual Studio. original is the path the folder
// had when CMake ran.
std::vector<std::vector<std::string>> build_commands(const fs::path& build, const fs::path& original,
                                                     const std::string& config);

std::vector<std::vector<std::string>> read_compile_commands(const fs::path& p, const fs::path& build,
                                                           const std::string& config);

// The commands in one .vcxproj file made by CMake.
std::vector<std::vector<std::string>> read_vcxproj(std::string_view text, const std::string& compiler,
                                                   const std::string& config);

// Splits options such as those in CMAKE_CXX_FLAGS in the way of this system.
std::vector<std::string> split_flags(std::string_view flags);

// True for cl and clang-cl.
bool msvc_style(const std::vector<std::string>& command);

// Drops -c, -o, MSVC's output files and the source file.
std::vector<std::string> compile_flags(const std::vector<std::string>& command);

// The include folders of a compile command.
std::vector<fs::path> include_dirs(const std::vector<std::string>& command);
