// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "author.h"
#include "report.h"

// Runs the whole check, twice if both a shared and a static build are wanted.
std::vector<Report> check(const Options& opt);

// Looks for paths of the author's machine in installed text files.
void check_leaked_paths(const Workspace& ws, Report& report);

// Names from "contains: Foo::bar but the target was not found".
std::vector<std::string> targets_not_found(const std::string& cmake_output);

// Names the linker could not resolve.
std::vector<std::string> undefined_symbols(const std::string& linker_output);
