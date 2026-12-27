// SPDX-License-Identifier: GPL-3.0-or-later
#include "commands.h"

#include <algorithm>

#include "cmake_files.h"
#include "run.h"

namespace {

// Backslashes are part of Windows paths and escape only a quote.
std::vector<std::string> split_windows(std::string_view s) {
  std::vector<std::string> out;
  std::string cur;
  bool quote = false, have = false;
  for (size_t i = 0; i < s.size(); ++i) {
    size_t slashes = 0;
    while (i < s.size() && s[i] == '\\') ++slashes, ++i;
    const bool before_quote = i < s.size() && s[i] == '"';
    cur.append(before_quote ? slashes / 2 : slashes, '\\');
    have = have || slashes;
    if (i >= s.size()) break;
    if (before_quote) {
      if (slashes % 2)
        cur += '"';
      else
        quote = !quote;
      have = true;
    } else if (!quote && (s[i] == ' ' || s[i] == '\t')) {
      if (have) out.push_back(cur);
      cur.clear();
      have = false;
    } else {
      cur += s[i];
      have = true;
    }
  }
  if (have) out.push_back(cur);
  return out;
}

#ifdef _WIN32
std::vector<std::string> split_command(std::string_view s) { return split_windows(s); }

// Makefiles for MinGW get short names, such as A_B~1, for folders with spaces.
std::string without_short_name(std::string arg) {
  if (!contains(arg, "~")) return arg;
  const size_t start = arg.starts_with("-I") ? 2 : 0;
  std::error_code ec;
  if (fs::is_directory(arg.substr(start), ec)) arg.replace(start, arg.npos, real_path(arg.substr(start)).generic_string());
  return arg;
}
#else
std::string without_short_name(std::string arg) { return arg; }
std::vector<std::string> split_command(std::string_view s) { return shell_split(s); }
#endif

// The value of "key": "value" in a line of JSON.
bool json_value(const std::string& line, std::string_view key, std::string& value) {
  const std::string head = "\"" + std::string(key) + "\": \"";
  size_t at = line.find(head);
  if (at == line.npos) return false;
  value.clear();
  for (size_t i = at + head.size(); i < line.size() && line[i] != '"'; ++i) {
    if (line[i] == '\\' && i + 1 < line.size()) ++i;
    value += line[i];
  }
  return true;
}

// The text between <name> and </name>, with XML entities replaced.
std::string element(std::string_view xml, std::string_view name) {
  const std::string open = "<" + std::string(name) + ">", close = "</" + std::string(name) + ">";
  const size_t from = xml.find(open), to = xml.find(close, from);
  if (from == xml.npos || to == xml.npos) return {};
  return std::string(xml.substr(from + open.size(), to - from - open.size()));
}

std::string without_entities(std::string s) {
  for (const auto& [from, to] : {std::pair{"&quot;", "\""}, {"&lt;", "<"}, {"&gt;", ">"}, {"&#xA;", "\n"}, {"&amp;", "&"}})
    s = replace_all(std::move(s), from, to);
  return s;
}

// A list such as "C:\\a;C:\\b;%(AdditionalIncludeDirectories)".
std::vector<std::string> items(const std::string& list) {
  std::vector<std::string> out;
  for (size_t at = 0; at <= list.size();) {
    const size_t end = std::min(list.find(';', at), list.size());
    std::string one = trim(std::string_view(list).substr(at, end - at));
    if (!one.empty() && !contains(one, "%(")) out.push_back(replace_all(one, "%3B", ";"));
    at = end + 1;
  }
  return out;
}

// The include option at the start of arg, or an empty string.
std::string_view include_option(std::string_view arg, bool msvc) {
  if (!msvc) {
    for (std::string_view o : {"-isystem", "-iquote", "-I"})
      if (arg.starts_with(o)) return o;
    return {};
  }
  for (std::string_view o : {"/external:I", "-external:I", "/imsvc", "-imsvc", "/I", "-I"})
    if (arg.starts_with(o)) return o;
  return {};
}

}  // namespace

std::vector<std::vector<std::string>> read_compile_commands(const fs::path& p, const fs::path& build,
                                                           const std::string& config) {
  std::vector<std::vector<std::string>> out;
  std::string directory, command;
  for (const auto& line : split_lines(read_file(p))) {
    if (json_value(line, "directory", directory)) continue;
    if (!json_value(line, "command", command)) continue;
    std::vector<std::string> args;
    for (auto& a : split_command(command)) {
      // Makefiles for MinGW keep the include folders in a file.
      if (a.size() > 1 && a[0] == '@') {
        const fs::path below = fs::path(directory).lexically_relative(build);
        const std::string text = read_file(p.parent_path() / below / a.substr(1));
        if (!text.empty()) {
          for (auto& more : shell_split(text)) args.push_back(without_short_name(std::move(more)));
          continue;
        }
      }
      args.push_back(without_short_name(std::move(a)));
    }
    // CMake 3.20 with Ninja writes folders inside of the build folder relative to it.
    for (size_t i = 1; i < args.size(); ++i) {
      const size_t option = include_option(args[i], msvc_style(args)).size();
      if (!option) continue;
      const bool joined = args[i].size() > option;
      if (!joined && ++i == args.size()) break;
      const std::string folder = joined ? args[i].substr(option) : args[i];
      if (!fs::path(folder).is_absolute() && !directory.empty())
        args[i].replace(joined ? option : 0, args[i].npos, (fs::path(directory) / folder).generic_string());
    }
    // Ninja Multi-Config lists every file once for each configuration.
    if (std::any_of(args.begin(), args.end(), [&](const auto& a) {
          return a.starts_with("-DCMAKE_INTDIR=") && a != "-DCMAKE_INTDIR=\"" + config + "\"";
        }))
      continue;
    out.push_back(std::move(args));
  }
  return out;
}

std::vector<std::vector<std::string>> read_vcxproj(std::string_view text, const std::string& compiler,
                                                   const std::string& config) {
  // <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='Release|x64'">
  const size_t from = text.find("=='" + config + "|", text.find("<ItemDefinitionGroup"));
  if (from == text.npos) return {};
  const std::string group = element(text.substr(from, text.find("</ItemDefinitionGroup>", from) - from), "ClCompile");
  auto value = [&](std::string_view name) { return without_entities(element(group, name)); };

  std::vector<std::string> command{compiler};
  for (const auto& d : items(value("PreprocessorDefinitions"))) command.push_back("-D" + d);
  for (const auto& d : items(value("AdditionalIncludeDirectories"))) command.push_back("/I" + d);
  const auto standard = static_cast<std::ptrdiff_t>(command.size());
  if (value("ConformanceMode") == "true") command.push_back("/permissive-");
  if (std::string s = value("ExceptionHandling"); s == "Sync")
    command.push_back("/EHsc");
  else if (s == "Async")
    command.push_back("/EHa");
  if (value("RuntimeTypeInfo") == "false") command.push_back("/GR-");
  if (std::string s = value("RuntimeLibrary"); s.starts_with("MultiThreaded"))
    command.push_back(std::string(contains(s, "DLL") ? "/MD" : "/MT") + (contains(s, "Debug") ? "d" : ""));
  for (auto& o : split_windows(value("AdditionalOptions")))
    if (!contains(o, "%(")) command.push_back(std::move(o));
  command.push_back("/c");

  std::vector<std::vector<std::string>> out;
  constexpr std::string_view key = "<ClCompile Include=\"";
  for (size_t at = 0; (at = text.find(key, at)) != text.npos;) {
    at += key.size();
    out.push_back(command);
    const std::string file = without_entities(std::string(text.substr(at, text.find('"', at) - at)));
    const bool c_file = lower(fs::path(file).extension().generic_string()) == ".c";
    // stdcpp20, stdcpplatest, stdc17
    if (const std::string s = value(c_file ? "LanguageStandard_C" : "LanguageStandard"); s.starts_with(c_file ? "stdc" : "stdcpp"))
      out.back().insert(out.back().begin() + standard, "/std:c" + (c_file ? s.substr(4) : "++" + s.substr(6)));
    out.back().push_back(file);
  }
  return out;
}

std::vector<std::vector<std::string>> build_commands(const fs::path& build, const fs::path& original,
                                                     const std::string& config) {
  if (fs::path json = build / "compile_commands.json"; fs::exists(json)) return read_compile_commands(json, original, config);
  std::vector<fs::path> projects;
  std::string compiler;  // the same program for both languages
  for (const auto& p : list_files(build)) {
    if (p.extension() == ".vcxproj" && !is_inside(p, build / "CMakeFiles")) projects.push_back(p);
    if ((p.filename() != "CMakeCXXCompiler.cmake" && p.filename() != "CMakeCCompiler.cmake") || !compiler.empty()) continue;
    for (const auto& c : parse_cmake(read_file(p)))
      if (c.name == "set" && c.args.size() > 1 && (c.args[0] == "CMAKE_CXX_COMPILER" || c.args[0] == "CMAKE_C_COMPILER")) compiler = c.args[1];
  }
  std::vector<std::vector<std::string>> out;
  if (compiler.empty()) return out;
  for (const auto& p : projects)
    for (auto& c : read_vcxproj(read_file(p), compiler, config)) out.push_back(std::move(c));
  return out;
}

std::vector<std::string> split_flags(std::string_view flags) { return split_command(flags); }

bool msvc_style(const std::vector<std::string>& command) {
  return !command.empty() && lower(fs::path(command[0]).stem().string()).ends_with("cl");
}

std::vector<std::string> compile_flags(const std::vector<std::string>& command) {
  std::vector<std::string> out;
  const bool msvc = msvc_style(command);
  for (size_t i = 0; i + 1 < command.size(); ++i) {
    std::string a = command[i];
    if (msvc) {
      const std::string_view name = std::string_view(a).substr(!a.empty() && (a[0] == '/' || a[0] == '-'));
      if (name == "c" || name == "TP" || name == "TC" || name == "FS" || name == "showIncludes" ||
          name.starts_with("Fo") || name.starts_with("Fd"))
        continue;
      // One way to write paths, so they can be compared.
      if (!include_option(a, true).empty()) a = replace_all(a, "\\", "/");
    } else if (a == "-o") {
      ++i;
      continue;
    } else if (a == "-c") {
      continue;
    }
    out.push_back(std::move(a));
  }
  return out;
}

std::vector<fs::path> include_dirs(const std::vector<std::string>& command) {
  std::vector<fs::path> out;
  const bool msvc = msvc_style(command);
  for (size_t i = 1; i < command.size(); ++i) {
    const size_t option = include_option(command[i], msvc).size();
    if (!option) continue;
    if (command[i].size() > option)
      out.emplace_back(command[i].substr(option));
    else if (i + 1 < command.size())
      out.emplace_back(command[++i]);
  }
  return out;
}
