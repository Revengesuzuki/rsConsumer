// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "author.h"
#include "report.h"

// Adds the source to another project, as add_subdirectory and FetchContent do,
// and uses its libraries there. What fails is tried once more in the library's
// own build. Only what works there is a finding.
Report check_subproject(const Options& opt);
