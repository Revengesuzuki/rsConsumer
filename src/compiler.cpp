// SPDX-License-Identifier: GPL-3.0-or-later
#include "compiler.h"

#include <cstdlib>
#include <sstream>

#include "commands.h"

namespace {

constexpr int kCompileTimeout = 120;

// Files that the MSVC checks write.
fs::path scratch(const Workspace& ws, const char* name) { return ws.root() / "tmp" / name; }

}  // namespace

RunResult Compiler::preprocess(const std::vector<std::string>& command, const fs::path& header) const {
  auto args = command;
  if (msvc_style(command))
    args.insert(args.end(), {"/w", "/P", "/Fi" + scratch(ws, "header.i").generic_string(), "/Tp" + header.generic_string()});
  else
    args.insert(args.end(), {"-w", "-E", "-o", kNullDevice, "-x", "c++", header.generic_string()});
  return run(args, ws.root(), kCompileTimeout);
}

RunResult Compiler::compile(const std::vector<std::string>& command, const fs::path& header, const char* lang) const {
  auto args = command;
  if (msvc_style(command)) {
    const fs::path empty = scratch(ws, "empty.cpp");
    if (!fs::exists(empty)) write_file(empty, "\n");
    args.insert(args.end(), {"/w", "/Zs", "/FI" + header.generic_string(),
                             (std::string_view(lang) == "c" ? "/Tc" : "/Tp") + empty.generic_string()});
  } else {
    args.insert(args.end(), {"-w", "-fsyntax-only", "-include", header.generic_string(), "-x", lang, kNullDevice});
  }
  return run(args, ws.root(), kCompileTimeout);
}

std::vector<fs::path> Compiler::system_dirs(const std::vector<std::string>& command) const {
  std::vector<fs::path> out;
  if (msvc_style(command)) {  // a developer prompt sets this variable
    std::istringstream dirs(get_env("INCLUDE"));
    for (std::string d; std::getline(dirs, d, ';');)
      if (!d.empty()) out.emplace_back(d);
    return out;
  }
  auto args = command;
  args.insert(args.end(), {"-E", "-v", "-o", kNullDevice, "-x", "c++", kNullDevice});
  bool in = false;
  for (const auto& l : split_lines(run(args, ws.root(), kCompileTimeout).output)) {
    if (l.starts_with("#include <...>"))
      in = true;
    else if (l.starts_with("End of search list"))
      in = false;
    else if (in)
      out.emplace_back(trim(l));
  }
  return out;
}

std::string first_error(const std::string& output) {
  for (const auto& l : split_lines(output))
    if (contains(l, "error:") || contains(l, "error C")) return l;
  return {};
}

// Clang shows the line itself only below the message.
bool stops_itself(const std::string& output) {
  const auto lines = split_lines(output);
  for (size_t i = 0; i < lines.size(); ++i)
    if (contains(lines[i], "error:") || contains(lines[i], "error C"))
      return contains(lines[i], "#error") || (i + 1 < lines.size() && contains(lines[i + 1], "#error"));
  return false;
}

// GCC: "file:1:10: fatal error: x.h: No such file or directory"
// Clang: "file:1:10: fatal error: 'x.h' file not found"
// Clang, if <> should have been "": "error: 'x.h' file not found with <angled> include"
// MSVC: "file(1,10): fatal error C1083: Cannot open include file: 'x.h': No such file or directory"
// clang-cl writes the place like MSVC and the message like Clang.
MissingFile missing_file(const std::string& output) {
  for (const auto& l : split_lines(output)) {
    size_t at = l.find("error: ");
    std::string rest;
    if (at != l.npos) {
      rest = l.substr(at + 7);
    } else if (at = l.find("error C"); at != l.npos) {
      constexpr std::string_view key = "Cannot open include file: ";
      const size_t text = l.find(key, at);
      if (text == l.npos) return {};
      rest = l.substr(text + key.size());
    } else {
      continue;
    }
    size_t end = 0;
    std::string name;
    if (end = rest.find("': No such file"); end != rest.npos && rest[0] == '\'')
      name = rest.substr(1, end - 1);
    else if (end = rest.find(": No such file"); end != rest.npos)
      name = rest.substr(0, end);
    else if (end = rest.find("' file not found"); end != rest.npos && rest[0] == '\'')
      name = rest.substr(1, end - 1);
    else
      return {};
    // "file(1,10): " or "file(1): ", else "file:1:10: ". The first colon can
    // belong to a drive letter.
    size_t place = l.rfind("): ", at);
    place = place == l.npos ? l.npos : l.rfind('(', place);
    if (place == l.npos) place = l.find(':', l.size() > 2 && l[1] == ':' ? 2 : 0);
    if (place >= at) return {};
    return {name, l, fs::path(l.substr(0, place)).lexically_normal(), std::atoi(l.c_str() + place + 1)};
  }
  return {};
}
