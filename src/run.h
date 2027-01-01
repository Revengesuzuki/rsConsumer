// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

struct RunResult {
  int code = -1;
  bool timed_out = false;
  std::string output;  // stdout and stderr together
  bool ok() const { return code == 0; }
};

// Runs a program without a shell and waits for it. The whole process group is
// killed when the time limit is reached or the user presses Ctrl-C.
// A name without a folder is looked for only in the absolute folders of PATH.
RunResult run(const std::vector<std::string>& args, const fs::path& cwd, int timeout_seconds);

void install_signal_handlers();
bool interrupted();

// The null device, for compilers that insist on an output file.
extern const char* const kNullDevice;

// Creates a new folder with a random name below parent.
fs::path make_temp_folder(const fs::path& parent);
// Removes the folder, also what is read-only in it. Links are removed and never
// followed. False if something is left.
bool remove_folder(const fs::path& folder);
// The path as CMake and the compiler will print it: absolute, without links.
// On Windows also without short names such as RUNNER~1.
fs::path real_path(const fs::path& p);
// An empty value removes the variable.
void set_env(const char* name, const std::string& value);
// Opens those of stdin, stdout and stderr that are closed. Otherwise the next file
// that is opened takes that place, and gets what was meant for the terminal.
void open_standard_streams();

#ifdef _WIN32
// The keys of CMake's package registry below HKEY_CURRENT_USER, those above first.
std::vector<fs::path> package_registry_keys();
// Removes the entries for folders inside of root, and keys that are empty and not
// in had.
void forget_packages(const fs::path& root, const std::vector<fs::path>& had);
#endif
