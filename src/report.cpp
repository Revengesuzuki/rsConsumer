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
  if (!stopped.empty()) return 2;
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

int exit_code(const std::vector<Report>& reports) {
  bool none = reports.empty();
  for (const auto& r : reports) {
    if (r.exit_code() == 1) return 1;
    none = none || r.exit_code() == 2;
  }
  return none ? 2 : 0;
}

void print_report(std::ostream& out, const Report& r) {
  if (!r.build.empty()) out << "== " << r.build << " build ==\n";
  if (!r.stopped.empty()) {
    out << "No result: " << r.stopped << "\n";
    return;
  }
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

namespace {

// Compiler output can contain any bytes, JSON has to be valid UTF-8.
std::string json(std::string_view s) {
  std::string out = "\"";
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += s[i];
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\t') {
      out += "\\t";
    } else if (c < 0x20 || c == 0x7f) {
      constexpr char hex[] = "0123456789abcdef";
      out += "\\u00";
      out += hex[c >> 4];
      out += hex[c & 15];
    } else if (c < 0x80) {
      out += s[i];
    } else {
      const size_t n = c >= 0xc2 && c < 0xe0 ? 2 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
      bool good = n && i + n <= s.size();
      for (size_t k = 1; good && k < n; ++k) good = (static_cast<unsigned char>(s[i + k]) & 0xc0) == 0x80;
      if (good && n > 2) {
        // No overlong forms, surrogates or values above U+10FFFF.
        const auto d = static_cast<unsigned char>(s[i + 1]);
        good = !(c == 0xe0 && d < 0xa0) && !(c == 0xed && d >= 0xa0) && !(c == 0xf0 && d < 0x90) &&
               !(c == 0xf4 && d >= 0x90);
      }
      if (good) {
        out.append(s.substr(i, n));
        i += n - 1;
      } else {
        out += "\\ufffd";
      }
    }
  }
  return out + "\"";
}

std::string json_list(const std::vector<std::string>& v) {
  std::vector<std::string> parts;
  for (const auto& s : v) parts.push_back(json(s));
  return "[" + join(parts, ", ") + "]";
}

const char* level_name(Level l) {
  return l == Level::Error ? "finding" : l == Level::Note ? "note" : "not-checked";
}

std::string annotation(std::string s) {
  s = replace_all(std::move(s), "%", "%25");
  s = replace_all(std::move(s), "\r", "%0D");
  return replace_all(std::move(s), "\n", "%0A");
}

}  // namespace

void print_json(std::ostream& out, const std::vector<Report>& reports) {
  out << "{\n  \"rsconsumer\": " << json(RSCONSUMER_VERSION) << ",\n  \"format\": 1,\n  \"exit_code\": "
      << exit_code(reports) << ",\n  \"builds\": [";
  for (size_t i = 0; i < reports.size(); ++i) {
    const Report& r = reports[i];
    out << (i ? "," : "") << "\n    {\n      \"build\": " << json(r.build.empty() ? "default" : r.build)
        << ",\n      \"no_result_because\": " << (r.stopped.empty() ? "null" : json(r.stopped))
        << ",\n      \"usable_targets\": " << json_list(r.usable) << ",\n      \"unusable_targets\": "
        << json_list(r.unusable) << ",\n      \"headers_followed\": " << r.headers_scanned << ",\n      \"results\": [";
    for (size_t k = 0; k < r.findings.size(); ++k) {
      const Finding& f = r.findings[k];
      out << (k ? "," : "") << "\n        {\"level\": \"" << level_name(f.level) << "\", \"kind\": " << json(f.kind)
          << ",\n         \"subject\": " << json(f.subject) << ",\n         \"message\": " << json(f.message)
          << ",\n         \"evidence\": " << json_list(f.evidence) << "}";
    }
    out << (r.findings.empty() ? "]" : "\n      ]") << "\n    }";
  }
  out << "\n  ]\n}\n";
}

void print_annotations(std::ostream& out, const std::vector<Report>& reports) {
  for (const auto& r : reports) {
    const std::string where = r.build.empty() ? "" : " (" + r.build + " build)";
    if (!r.stopped.empty()) out << "::error title=rsConsumer has no result" << where << "::" << annotation(r.stopped) << "\n";
    for (const auto& f : r.findings)
      if (f.level != Level::Unchecked)
        out << (f.level == Level::Error ? "::error" : "::notice") << " title=" << f.kind << where
            << "::" << annotation(f.subject + ": " + f.message) << "\n";
  }
}
