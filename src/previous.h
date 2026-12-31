// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

#include "author.h"
#include "report.h"

// Installs the previous version too, and does with both what its consumers do.
// Only what works with the previous version and not with this one is a loss. now
// is this version if it is installed already, or null.
Report check_previous(const Options& opt, std::unique_ptr<Workspace> now);
