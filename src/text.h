// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

std::string read_file(const fs::path& p);
void write_file(const fs::path& p, std::string_view text);

std::vector<std::string> split_lines(std::string_view s);
std::string trim(std::string_view s);
std::string lower(std::string_view s);
bool contains(std::string_view s, std::string_view part);
std::string replace_all(std::string s, std::string_view from, std::string_view to);
std::string join(const std::vector<std::string>& v, std::string_view sep);

// Splits a POSIX shell command line into arguments.
std::vector<std::string> shell_split(std::string_view s);

// The commands in a compile_commands.json file, in file order. build is the
// folder it was written for, which may have been moved since.
std::vector<std::vector<std::string>> read_compile_commands(const fs::path& p, const fs::path& build);

// True if text mentions path as a whole path, so /a/src does not match /a/src2.
bool mentions_path(std::string_view text, std::string_view path);

// Lexical check, no symlinks are followed.
bool is_inside(const fs::path& child, const fs::path& parent);

// All regular files below root, sorted. Symlinked directories are not entered.
std::vector<fs::path> list_files(const fs::path& root);
