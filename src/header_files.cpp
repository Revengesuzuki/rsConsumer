// SPDX-License-Identifier: GPL-3.0-or-later
#include "header_files.h"

#include <algorithm>

#include "commands.h"

bool any_part(const fs::path& p, std::initializer_list<std::string_view> names) {
  for (const auto& part : p) {
    std::string s = lower(part.generic_string());
    if (std::find(names.begin(), names.end(), s) != names.end()) return true;
  }
  return false;
}

bool main_header(const fs::path& p) {
  std::string e = lower(p.extension().generic_string());
  return e == ".h" || e == ".hh" || e == ".hpp" || e == ".hxx" || e == ".h++";
}

bool module_file(const fs::path& p) {
  std::string e = lower(p.extension().generic_string());
  if (e == ".cpp" || e == ".cc" || e == ".cxx") {
    const auto lines = split_lines(read_file(p));
    return std::any_of(lines.begin(), lines.end(), [](const auto& l) { return l.starts_with("export module "); });
  }
  return e == ".cppm" || e == ".ixx" || e == ".ccm" || e == ".cxxm" || e == ".c++m" || e == ".mxx" || e == ".mpp";
}

bool header_like(const fs::path& p) {
  std::string e = lower(p.extension().generic_string());
  return main_header(p) || e == ".inl" || e == ".ipp" || e == ".tpp" || e == ".tcc" || e == ".txx" ||
         e == ".inc" || e == ".def" || e.empty();
}

namespace {

// foo_p.h and foo_internal.h are common names for private headers.
bool private_name(const fs::path& p) {
  const std::string s = lower(p.stem().generic_string());
  return s.ends_with("_p") || contains(s, "private") || contains(s, "internal") || s.ends_with("_intern") || s.ends_with("_impl") || s.ends_with("-impl");
}

}  // namespace

bool private_header(const fs::path& p) {
  return private_name(p) || any_part(p, {"detail", "details", "_detail", "impl", "_impl", "internal", "internals", "_internal",
                      "private", "priv", "experimental", "deprecated"});
}

bool third_party(const fs::path& p) {
  return any_part(p, {"_deps", "third_party", "thirdparty", "third-party", "3rdparty", "3rd_party", "3rd-party",
                      "external", "externals", "extern", "deps", "vendor", "vendored", "submodules", "test",
                      "tests", "testing", "example", "examples", "benchmark", "benchmarks"});
}

bool same_project(const Workspace& ws, const fs::path& in_source, const fs::path& header) {
  fs::path project, path;  // the last folder with such a name, and the one in it
  bool next = false;
  for (const auto& part : in_source.parent_path()) {
    path /= part;
    if (next) project = path;
    next = third_party(part);
    if (next) project = path;
  }
  if (project.empty()) return false;
  const std::string text = read_file(header);
  for (const auto& p : list_files(ws.source_now() / project))
    if (p.filename() == header.filename() && read_file(p) == text) return true;
  return false;
}

std::vector<IncludeLine> include_lines(std::string_view text) {
  std::vector<IncludeLine> out;
  bool comment = false;
  int number = 0;
  for (const auto& line : split_lines(text)) {
    ++number;
    // Remove comments, but not what looks like one in a string or in <a//b.h>.
    std::string s;
    char close = 0;
    for (size_t i = number == 1 && line.starts_with("\xef\xbb\xbf") ? 3 : 0; i < line.size(); ++i) {
      if (comment) {
        if (line.compare(i, 2, "*/") == 0) comment = false, ++i;
      } else if (close) {
        s += line[i];
        if (line[i] == close)
          close = 0;
        else if (line[i] == '\\' && close == '"' && i + 1 < line.size())
          s += line[++i];
      } else if (line.compare(i, 2, "/*") == 0) {
        comment = true;
        ++i;
      } else if (line.compare(i, 2, "//") == 0) {
        break;
      } else {
        if (line[i] == '"') close = '"';
        if (line[i] == '<' && trim(s).starts_with("#") && contains(s, "include")) close = '>';
        s += line[i];
      }
    }
    s = trim(s);
    if (s.empty() || s[0] != '#') continue;
    s = trim(std::string_view(s).substr(1));
    if (!s.starts_with("include")) continue;
    s = trim(std::string_view(s).substr(7));
    if (s.empty() || (s[0] != '"' && s[0] != '<')) continue;
    size_t end = s.find(s[0] == '"' ? '"' : '>', 1);
    if (end != s.npos && end > 1) out.push_back({s.substr(1, end - 1), s[0] == '"', number});
  }
  return out;
}

bool same_or_below(const std::string& path, const std::string& name) {
  return path == name || (path.size() > name.size() && path.ends_with(name) && path[path.size() - name.size() - 1] == '/');
}

std::string without_dots(std::string name) {
  name = fs::path(name).lexically_normal().generic_string();
  while (name.starts_with("../")) name.erase(0, 3);
  return name;
}

std::set<fs::path> prefix_dirs(const Workspace& ws, const CompileCommands& commands) {
  std::set<fs::path> out;
  for (const auto& c : commands)
    for (const auto& d : include_dirs(c))
      if (is_inside(d, ws.prefix())) out.insert(d.lexically_normal());
  return out;
}

bool header_for_c(const Workspace& ws, const fs::path& header) {
  if (header.extension() != ".h") return false;
  const std::string text = read_file(header);
  if (contains(text, "__cplusplus") && contains(text, "extern \"C\"")) return true;
  if (!ws.own_prefix()) return false;
  for (const auto& c : author_commands(ws)) {
    if (c.empty() || fs::path(c.back()).extension() != ".c" || !is_inside(c.back(), ws.source())) continue;
    for (const auto& i : include_lines(read_file(ws.source_now() / fs::path(c.back()).lexically_relative(ws.source()))))
      if (same_or_below(header.generic_string(), without_dots(i.name))) return true;
  }
  return false;
}

CompileCommands author_commands(const Workspace& ws) {
  CompileCommands out = build_commands(ws.build_now(), ws.build(), ws.config());
  for (const auto& dir : ws.inner_builds())
    for (auto& c : read_compile_commands(ws.build_now() / dir / "compile_commands.json", ws.build() / dir, ws.config())) out.push_back(std::move(c));
  return out;
}

namespace {

// Source files of the libraries that a project inside of the build makes. There
// is no answer of the file API for it, so the names of the files have to do.
void add_inner_sources(const Workspace& ws, const fs::path& dir, const std::set<std::string>* only, std::set<fs::path>& out) {
  std::set<std::string> installed, libraries;
  for (const auto& p : list_files(ws.prefix())) installed.insert(library_name(p));
  for (const auto& p : list_files(ws.build_now() / dir)) {
    const std::string name = library_name(p), end = fs::path(name).extension().generic_string();
    if (end != ".a" && end != ".so" && end != ".dylib" && end != ".lib") continue;
    if (only && installed.count(name) && !only->count(name)) continue;
    const std::string stem = fs::path(name).stem().generic_string();
    libraries.insert({stem, stem.starts_with("lib") ? stem.substr(3) : stem});
  }
  for (const auto& c : read_compile_commands(ws.build_now() / dir / "compile_commands.json", ws.build() / dir, ws.config()))
    for (const auto& a : c) {  // CMakeFiles/toy.dir/toy.cpp.o
      const std::string s = replace_all(a, "\\", "/");
      const size_t from = s.find("CMakeFiles/"), to = s.find(".dir/", from);
      if (from != s.npos && to != s.npos && libraries.count(s.substr(from + 11, to - from - 11))) out.insert(fs::path(c.back()).lexically_normal());
    }
}

}  // namespace

std::string library_name(const fs::path& file) {
  const std::string s = file.filename().generic_string();
  auto digit = [&](size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
  std::string out;
  for (size_t i = 0; i < s.size();) {
    size_t end = i + 1;
    if (s[i] == '.')
      while (digit(end)) ++end;
    if (end == i + 1 || (end < s.size() && s[end] != '.')) {
      out += s[i++];
    } else {
      i = end;  // .12 with nothing else before the next point
    }
  }
  return out;
}

namespace {

std::vector<std::string> values(const std::string& text, std::string_view key) {
  std::vector<std::string> out;
  for (size_t at = 0; (at = text.find(key, at)) != text.npos;) {
    at += key.size();
    out.push_back(text.substr(at, text.find('"', at) - at));
  }
  return out;
}

// What CMake's file API says about the libraries that are installed, or those
// with a name in only, and about those that they are made of. It writes one JSON
// file for each target.
std::vector<std::string> library_answers(const Workspace& ws, const std::set<std::string>* only) {
  struct Target {
    std::string id, text;
    bool counts = false;
  };
  std::vector<Target> targets;
  for (const auto& p : list_files(ws.build_now() / ".cmake/api/v1/reply")) {
    if (!p.filename().string().starts_with("target-")) continue;
    Target t{"", read_file(p)};
    if (const auto own = values(t.text, "\n\t\"id\" : \""); !own.empty()) t.id = own.front();
    if (contains(t.text, "_LIBRARY\"")) targets.push_back(std::move(t));  // the type
  }
  // Those that are installed, and those that they are made of.
  for (auto& t : targets) t.counts = contains(t.text, "\n\t\"install\" :");
  if (std::none_of(targets.begin(), targets.end(), [](const auto& t) { return t.counts; }))
    for (auto& t : targets) t.counts = true;
  if (only)
    for (auto& t : targets)
      if (const auto file = values(t.text, "\"nameOnDisk\" : \""); !file.empty() && !only->count(library_name(file.front()))) t.counts = false;
  for (bool more = true; more;) {
    more = false;
    for (const auto& t : targets)
      if (t.counts)
        for (const auto& id : values(t.text, "\"id\" : \""))
          for (auto& other : targets)
            if (!other.counts && other.id == id) more = other.counts = true;
  }
  std::vector<std::string> out;
  for (auto& t : targets)
    if (t.counts) out.push_back(std::move(t.text));
  return out;
}

}  // namespace

std::set<std::string> libraries_behind(const Workspace& ws, const std::set<std::string>& names) {
  std::set<std::string> out;
  for (const auto& text : library_answers(ws, &names))
    for (const auto& file : values(text, "\"nameOnDisk\" : \"")) out.insert(file);
  return out;
}

std::set<fs::path> library_sources(const Workspace& ws, const std::set<std::string>* only) {
  std::set<fs::path> out;
  for (const auto& text : library_answers(ws, only))
    for (const auto& p : values(text, "\"path\" : \"")) out.insert((ws.source() / p).lexically_normal());
  for (const auto& dir : ws.inner_builds()) add_inner_sources(ws, dir, only, out);
  return out;
}

std::vector<std::string> link_fragments(const Workspace& ws) {
  std::vector<std::string> out;
  for (const auto& p : list_files(ws.build_now() / ".cmake/api/v1/reply"))
    if (p.filename().string().starts_with("target-"))
      for (const auto& text : values(read_file(p), "\"fragment\" : \""))
        for (auto& f : shell_split(text))
          if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(std::move(f));
  return out;
}

std::set<fs::path> author_include_dirs(const Workspace& ws) {
  std::set<fs::path> out;
  if (!ws.own_prefix()) return out;
  for (const auto& c : author_commands(ws))
    for (const auto& d : include_dirs(c)) {
      if (is_inside(d, ws.build())) out.insert(ws.build_now() / d.lexically_relative(ws.build()));
      if (is_inside(d, ws.source())) out.insert(ws.source_now() / d.lexically_relative(ws.source()));
    }
  return out;
}
