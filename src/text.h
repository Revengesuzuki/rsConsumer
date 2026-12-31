// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

// No header or CMake file is longer. What comes after that is left out, so that
// a strange file cannot use up the memory.
constexpr size_t kMostOfAFile = 256 << 20;
std::string read_file(const fs::path& p);
void write_file(const fs::path& p, std::string_view text);

std::string get_env(const char* name);  // empty if it is not set

// Adds to the output of a program. If that gets too long, the middle is dropped.
void add_output(std::string& output, const char* text, size_t size);

std::vector<std::string> split_lines(std::string_view s);
std::string trim(std::string_view s);
std::string lower(std::string_view s);
// How many bytes the UTF-8 character at s[i] has, or 0 if it is not valid.
size_t utf8_length(std::string_view s, size_t i);

// Every byte that is not part of a valid character becomes a question mark.
std::string valid_utf8(std::string_view s);

// Text of a library as it can be printed. GitHub would take a line for a command
// if it starts with two colons, after blanks of any kind, or has ##[ in it. A
// carriage return starts a new line there too, and a terminal obeys other
// control characters.
std::string printable(std::string_view s);

// Visual Studio's compiler writes paths in the code page of the system, where a
// letter such as U+011F turns into "g" or "?". True if written can be exact with
// other characters in place of those outside of ASCII.
bool same_except_letters(std::string_view written, std::string_view exact);

bool contains(std::string_view s, std::string_view part);
std::string replace_all(std::string s, std::string_view from, std::string_view to);
std::string join(const std::vector<std::string>& v, std::string_view sep);

// Splits a POSIX shell command line into arguments.
std::vector<std::string> shell_split(std::string_view s);

bool name_char(char c);  // a letter, a digit or _
// True if text has word in it, and not only as a part of a longer name.
bool has_word(std::string_view text, std::string_view word);

// True if text mentions path as a whole path, so /a/src does not match /a/src2.
bool mentions_path(std::string_view text, std::string_view path);

// Lexical check, no symlinks are followed.
bool is_inside(const fs::path& child, const fs::path& parent);

// False for a folder, unlike fs::exists.
bool is_file(const fs::path& p);

// All regular files below root, sorted. Symlinked directories are not entered.
std::vector<fs::path> list_files(const fs::path& root);
