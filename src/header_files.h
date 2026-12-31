// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <initializer_list>
#include <set>

#include "author.h"

// Compiler and flags of consumers that built, with paths into the current prefix.
using CompileCommands = std::vector<std::vector<std::string>>;

struct IncludeLine {
  std::string name;
  bool quoted = false;
  int line = 0;
};
std::vector<IncludeLine> include_lines(std::string_view text);

// True if one of the folders, or the file name, is in the list.
bool any_part(const fs::path& p, std::initializer_list<std::string_view> names);

bool main_header(const fs::path& p);  // .h, .hpp and so on
bool module_file(const fs::path& p);  // the interface of a C++20 module, reads files such as .cpp
bool header_like(const fs::path& p);  // also .inl, .ipp and files without extension

// Folders such as detail/ and names such as foo_internal.h, which users are not
// meant to include.
bool private_header(const fs::path& relative);
bool third_party(const fs::path& relative);

// True if name is the end of path, in whole folder names.
bool same_or_below(const std::string& path, const std::string& name);
std::string without_dots(std::string name);  // no leading ../

// The include folders of the consumers that are in the prefix.
std::set<fs::path> prefix_dirs(const Workspace& ws, const CompileCommands& commands);

// True for an installed header that C programs can include: it asks for
// __cplusplus and has extern "C", or a C file of the author includes it.
bool header_for_c(const Workspace& ws, const fs::path& header);

// The commands of the author's build, also those of the projects inside of it.
CompileCommands author_commands(const Workspace& ws);

// True if an installed header comes from the same bundled project as a file of
// the source, for example from external/toy.
bool same_project(const Workspace& ws, const fs::path& in_source, const fs::path& header);

// The name of a library file without its version, because CMake writes liba.so in
// one place and liba.so.1.2 in another.
std::string library_name(const fs::path& file);

// The files that the author's build compiles into the installed libraries, and
// not only into tests or tools, with the paths they had then. With only, those of
// the libraries with these names.
std::set<fs::path> library_sources(const Workspace& ws, const std::set<std::string>* only = nullptr);

// The files of the libraries with these names, and of those that they link to in
// the author's build.
std::set<std::string> libraries_behind(const Workspace& ws, const std::set<std::string>& names);

// What the programs and libraries of the author's build give the linker: files,
// and options such as -lz.
std::vector<std::string> link_fragments(const Workspace& ws);

// Folders the author's own build searched, where they are now.
std::set<fs::path> author_include_dirs(const Workspace& ws);
