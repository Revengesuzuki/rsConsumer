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
RunResult run(const std::vector<std::string>& args, const fs::path& cwd, int timeout_seconds);

void install_signal_handlers();
bool interrupted();
