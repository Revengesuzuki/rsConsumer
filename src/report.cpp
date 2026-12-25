// SPDX-License-Identifier: GPL-3.0-or-later
#include "report.h"

#include <algorithm>
#include <ostream>

void Report::add(Finding f) {
  for (const auto& old : findings)
    if (old.kind == f.kind && old.subject == f.subject && old.message == f.message) return;
  findings.push_back(std::move(f));
}

size_t Report::count(Level level) const {
  return static_cast<size_t>(std::count_if(findings.begin(), findings.end(),
                                           [&](const Finding& f) { return f.level == level; }));
}

int Report::exit_code() const {
  if (count(Level::Error)) return 1;
  return usable.empty() ? 2 : 0;
}

namespace {

void section(std::ostream& out, const Report& r, Level level, const char* title) {
  if (!r.count(level)) return;
  out << "\n" << title << "\n";
  for (const auto& f : r.findings) {
    if (f.level != level) continue;
    out << "  [" << f.kind << "] " << f.subject << "\n      " << f.message << "\n";
    for (const auto& e : f.evidence) out << "      > " << e << "\n";
  }
}

std::string plural(size_t n, std::string_view one) {
  return std::to_string(n) + " " + std::string(one) + (n == 1 ? "" : "s");
}

}  // namespace

void print_report(std::ostream& out, const Report& r) {
  for (const auto& t : r.usable) out << "built a consumer for " << t << "\n";
  for (const auto& t : r.unusable) out << "NO consumer builds for " << t << "\n";
  if (r.headers_scanned)
    out << "followed the #include lines of " << plural(r.headers_scanned, "installed header") << "\n";

  section(out, r, Level::Error, "Findings");
  section(out, r, Level::Note, "Notes (these do not change the exit code)");
  section(out, r, Level::Unchecked, "Not checked");

  out << "\n";
  switch (r.exit_code()) {
    case 0:
      out << "Nothing found in " << plural(r.usable.size(), "target") << ".";
      break;
    case 1:
      out << plural(r.count(Level::Error), "finding") << ".";
      break;
    default:
      out << "No target could be tried, so there is no result.";
  }
  if (size_t n = r.count(Level::Unchecked)) out << " " << plural(n, "thing") << " not checked.";
  out << "\n";
}
