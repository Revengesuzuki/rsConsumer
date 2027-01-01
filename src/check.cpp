// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <tuple>

#include "commands.h"
#include "consumer.h"
#include "elf_files.h"
#include "includes.h"
#include "pkgconfig.h"
#include "previous.h"
#include "subproject.h"

namespace {

using Layout = Workspace::Layout;

bool is_thin_archive(const fs::path& p) {
  char start[8] = {};
  std::ifstream(p, std::ios::binary).read(start, sizeof start);
  return std::string_view(start, sizeof start) == "!<thin>\n";
}

// A package can name anything, also what no file system accepts.
bool is_folder(const fs::path& p) {
  std::error_code ec;
  return fs::is_directory(p, ec);
}

std::string relative(const Workspace& ws, const fs::path& p) {
  return "<prefix>/" + p.lexically_relative(ws.prefix()).generic_string();
}

}  // namespace

std::vector<std::string> error_lines(const Workspace& ws, const RunResult& r, size_t limit) {
  if (r.timed_out) return {"time limit reached"};
  std::vector<std::string> out;
  bool in = false;
  for (const auto& l : split_lines(r.output)) {
    if (!in && (l.starts_with("CMake Error") || contains(l, "error:") || contains(l, "undefined reference") ||
                contains(l, "cannot find") || l.starts_with("ld: ") || l.starts_with("Undefined symbols") ||
                contains(l, " error C") || contains(l, " error LNK") || contains(l, "No rule to make target")))
      in = true;
    if (!in || trim(l).empty()) continue;
    if (l.starts_with("Call Stack") || contains(l, "Possible reasons") || l.starts_with("-- ")) break;
    out.push_back(ws.pretty(l));
    if (out.size() == limit) break;
  }
  if (!out.empty() || r.ok()) return out;
  // Something else went wrong. The end of the log is better than nothing.
  for (const auto& l : split_lines(r.output))
    if (!trim(l).empty()) out.push_back(ws.pretty(l));
  if (out.size() > limit) out.erase(out.begin(), out.end() - static_cast<std::ptrdiff_t>(limit));
  return out;
}

namespace {

// Only the error of CMake that has the word in it, if there is one.
RunResult about(RunResult r, const std::string& word) {
  std::string block;
  for (const auto& l : split_lines(r.output + "\nCMake Error")) {
    if (l.starts_with("CMake Error")) {
      if (contains(block, word)) {
        r.output = block;
        return r;
      }
      block.clear();
    }
    block += l + "\n";
  }
  return r;
}

// CMake wraps its messages, so phrases can be split over lines.
std::string one_line(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\n' || c == '\t') c = ' ';
    if (c != ' ' || (!out.empty() && out.back() != ' ')) out += c;
  }
  return out;
}

// The errors in CMake's output, without its other messages.
std::string errors_only(const std::string& output) {
  std::string out;
  bool in = false;
  for (const auto& l : split_lines(output)) {
    if (!l.empty() && l[0] != ' ') in = l.starts_with("CMake Error");
    if (in) out += l + "\n";
  }
  return out;
}

// True if CMake or the package talks about components. A path or a name with
// that word in it does not count.
bool mentions_components(const std::string& text, const std::string& package) {
  std::istringstream words(lower(text));
  for (std::string w; words >> w;)
    if (contains(w, "component") && w.find_first_of("/\\") == w.npos && !contains(w, lower(package))) return true;
  return false;
}

}  // namespace

std::vector<std::string> packages_not_found(const std::string& output, const std::string& pkg) {
  std::set<std::string> names;
  // A package can look for others that it does not need. If there is an error
  // besides "it set Foo_FOUND to FALSE", only what the errors say counts.
  std::string s = one_line(errors_only(output));
  if (contains(s, "it set " + pkg + "_FOUND to FALSE") && s.find("CMake Error") == s.rfind("CMake Error")) s = one_line(output);
  for (std::string_view key : {"configuration file provided by \"", "configuration file for package \"", "Could NOT find "})
    for (size_t at = 0; (at = s.find(key, at)) != s.npos;) {
      at += key.size();
      size_t end = s.find_first_of("\" (:", at);
      if (end == s.npos) break;
      std::string n = s.substr(at, end - at);
      if (lower(n) != lower(pkg)) names.insert(n);
    }
  // pkg-config: "The following required packages were not found: - a - b>=2"
  constexpr std::string_view listed = "required packages were not found:";
  if (const size_t at = s.find(listed); at != s.npos) {
    std::istringstream words(s.substr(at + listed.size()));
    for (std::string dash, n; words >> dash >> n && dash == "-";) names.insert(n.substr(0, n.find_first_of("<>=")));
  }
  // CMake 3.20 does not name it in the error, only before: "-- Checking for module 'a>=2'"
  if (const size_t at = output.rfind("-- Checking for module"); at != output.npos && contains(s, "A required package was not found"))
    if (const size_t start = output.find('\'', at), end = output.find_first_of("'<>=", start + 1); start != output.npos && end != output.npos)
      names.insert(output.substr(start + 1, end - start - 1));
  // pkg-config finds a module and not what that one needs: "Package 'b',
  // required by 'a', not found", or "Package 'a' requires 'b >= 2' but ..."
  for (const auto& l : split_lines(output)) {
    const size_t start = l.find("Package '"), by = l.find("', required by '"), needs = l.find("' requires '");
    if (start == l.npos || (by == l.npos && needs == l.npos)) continue;
    std::string one = l.substr(start + 9, std::min(by, needs) - start - 9), other = l.substr(by != l.npos ? by + 16 : needs + 12);
    other = other.substr(0, other.find_first_of("' <>=!"));
    if (by != l.npos) std::swap(one, other);
    if (names.erase(one)) names.insert(other);
  }
  return {names.begin(), names.end()};
}

namespace {

// The folders in 'Imported target "a::a" includes non-existent path "x"'.
std::set<std::string> missing_folders(const std::string& output) {
  std::set<std::string> out;
  const std::string s = one_line(output);
  constexpr std::string_view key = "includes non-existent path \"";
  for (size_t at = 0; (at = s.find(key, at)) != s.npos;) {
    at += key.size();
    out.insert(s.substr(at, s.find('"', at) - at));
  }
  return out;
}

// "The following imported targets are referenced, but are missing: A::a B::b"
std::vector<std::string> referenced_targets(const std::string& text) {
  constexpr std::string_view key = "imported targets are referenced, but are missing: ";
  size_t at = text.find(key);
  if (at == text.npos) return {};
  at += key.size();
  std::vector<std::string> names;
  while (at < text.size()) {
    size_t end = std::min(text.find(' ', at), text.size());
    std::string word = text.substr(at, end - at);
    if (word == "Call" || word == "--" || word == "CMake") break;
    names.push_back(word);
    at = end + 1;
  }
  return names;
}

// The targets of other packages by way of which the missing ones are needed:
// 'The link interface of target "b::b" contains: c::c but the target was not found.'
std::vector<std::string> targets_between(const std::string& output, const std::string& missing) {
  std::vector<std::string> out;
  const std::string s = one_line(output);
  constexpr std::string_view key = "interface of target \"";
  for (size_t at = 0; (at = s.find(key, at)) != s.npos;) {
    at += key.size();
    const std::string name = s.substr(at, s.find('"', at) - at), tail = "\" contains: " + missing + " ";
    if (s.compare(at + name.size(), tail.size(), tail) == 0 && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
  }
  return out;
}

// dep for dep::dep
std::string name_space(const std::string& target) { return lower(target.substr(0, target.find("::"))); }

// What the author has to add to the config file.
std::string advice(const std::string& target) {
  constexpr std::string_view pkg = "PkgConfig::";
  if (!target.starts_with(pkg)) return "A find_dependency() call is probably missing.";
  return "find_dependency(PkgConfig) and pkg_check_modules(" + target.substr(pkg.size()) + " REQUIRED IMPORTED_TARGET ...) are probably missing.";
}

// True if pkg_check_modules() in a config file is what failed.
bool asks_pkg_config(const std::string& text) {
  return contains(text, "required packages were not found") || contains(text, "A required package was not found");
}

// The name without what people mix up: capital letters, - and _.
std::string letters_only(const std::string& name) {
  std::string out = lower(name);
  std::erase_if(out, [](char c) { return c == '-' || c == '_' || c == '.'; });
  return out;
}

// True for toy_net, toy-net and ToyNet if the package is toy, but not for toyota.
bool part_of(const std::string& name, const std::string& package) {
  if (name.size() <= package.size() || lower(name.substr(0, package.size())) != lower(package)) return false;
  const char next = name[package.size()];
  return !name_char(next) || next == '_' || (next >= 'A' && next <= 'Z');
}

// True for toyd, toy-s and toy2 if the name is toy, but not for toyxx. That one
// can be a library around toy.
bool same_but_ending(const std::string& a, const std::string& b) {
  const std::string &longer = a.size() > b.size() ? a : b, &shorter = a.size() > b.size() ? b : a;
  if (shorter.empty() || longer.size() > shorter.size() + 2 || !longer.starts_with(shorter)) return false;
  std::string end = longer.substr(shorter.size());
  std::erase_if(end, [](char c) { return c == '-' || c == '_' || c == '.' || (c >= '0' && c <= '9'); });
  return end.empty() || end == "d" || end == "s";
}

// What ${c} has to be to make toy_net out of toy_${c}, or an empty string.
std::string value_for(const std::string& pattern, const std::string& name) {
  const size_t from = pattern.find("${"), to = pattern.find('}', from);
  if (from == pattern.npos || to == pattern.npos || pattern.find("${", to) != pattern.npos) return {};
  const std::string before = pattern.substr(0, from), after = pattern.substr(to + 1);
  if (before.size() + after.size() == 0 || name.size() <= before.size() + after.size() || !name.starts_with(before) || !name.ends_with(after)) return {};
  return name.substr(before.size(), name.size() - before.size() - after.size());
}

// True if a command of the package from looks for pkg or includes its config file.
// With a variable in the name, component is what the variable has to be.
bool looks_for(const CMakeCommand& c, const PackageConfig& from, const PackageConfig& pkg, std::string& component) {
  if (c.args.empty()) return false;
  const bool find = c.name == "find_package" || c.name == "find_dependency";
  if (!find && c.name != "include") return false;
  std::string arg = replace_all(c.args[0], "${CMAKE_FIND_PACKAGE_NAME}", from.name);
  if (!find) arg = arg.substr(arg.rfind('/') + 1);
  const std::string name = find ? pkg.name : pkg.file.filename().generic_string();
  if (arg != name) component = value_for(arg, name);
  return arg == name || !component.empty();
}

}  // namespace

std::vector<std::string> packages_asked_for(const fs::path& config, bool gave_up) {
  const std::string code = gave_up ? cmake_code(read_file(config)) : "";
  std::vector<std::string> out;
  const auto commands = parse_cmake(read_file(config));
  // What is in a function counts if the file always calls it. A function can call
  // the next one, so this goes on until nothing new turns up.
  std::set<std::string> called;
  for (size_t before = 0;; before = called.size()) {
    int depth = 0;
    std::vector<bool> counts;  // of the functions around a command
    out.clear();
    for (const auto& c : commands) {
      const bool function = c.name == "function" || c.name == "macro";
      if (function) counts.push_back(!c.args.empty() && called.count(lower(c.args[0])));
      if (c.name == "if" || c.name == "foreach" || (function && !counts.back())) ++depth;
      if (c.name == "endif" || c.name == "endforeach") --depth;
      if ((c.name == "endfunction" || c.name == "endmacro") && !counts.empty()) {
        if (!counts.back()) --depth;
        counts.pop_back();
      }
      if (depth) continue;
      called.insert(c.name);
      if (c.args.empty() || (c.name != "find_package" && c.name != "find_dependency")) continue;
      if (c.name == "find_dependency" || contains(code, "NOT " + c.args[0] + "_FOUND") || std::find(c.args.begin(), c.args.end(), "REQUIRED") != c.args.end()) out.push_back(c.args[0]);
    }
    if (called.size() == before) break;
  }
  return out;
}

namespace {

// Only the ELF systems let a shared library go with symbols that nobody defines.
#if defined(_WIN32) || defined(__APPLE__)
constexpr bool kSharedToo = false;
#else
constexpr bool kSharedToo = true;
#endif

#ifdef __APPLE__
constexpr bool kAppleLinker = true;
#else
constexpr bool kAppleLinker = false;
#endif

const char* searched_places =
    "find_package looks in <prefix>/{lib,lib64,share}/cmake/<name>*/, <prefix>/{lib,lib64,share}/<name>*/ and a "
    "few more folders named after the package.";

class Checker {
 public:
  Checker(const Options& opt, Workspace& ws) : opt_(opt), ws_(ws), lab_(opt, ws) {}

  Report run() {
    ws_.arrange(Layout::Moved);
    for (const auto& t : exported_targets(ws_.prefix())) names_.push_back(t.name);
    auto configs = select(package_configs(ws_.prefix()));
    if (!opt_.packages.empty()) find_foreign_targets(configs);
    for (const auto& c : parts_first(configs)) {
      if (interrupted()) break;
      package(c);
    }
    for (const auto& [name, m] : mistakes_)
      if (!m.followers.empty())
        report_.findings[m.finding].message += " " + join(m.followers, ", ") + (m.followers.size() == 1 ? " links to it and does" : " link to it and do") +
                                               " not work either.";
    for (const auto& [missing, names] : on_request_)
      report_.add({Level::Unchecked, "needs-components", "target " + join(names, ", "),
                   (names.size() == 1 ? "needs " : "need ") + missing + ", and the package looks for that only if a component is asked for. "
                   "Name it with --components.", {}});
    ws_.arrange(Layout::Moved);
    for (const auto& [name, file, other] : tried_) {
      std::error_code ec;
      if (std::any_of(tried_.begin(), tried_.end(), [&](const auto& t) {
            return fs::equivalent(ws_.prefix() / std::get<2>(t), ws_.prefix() / file, ec);
          }))
        continue;
      const std::string folder = "<prefix>/" + file.parent_path().generic_string();
      report_.add({Level::Unchecked, "config-file", "<prefix>/" + file.generic_string(),
                   "was not tried, because find_package(" + name + ") loads <prefix>/" + other.generic_string() + "." +
                       (ws_.own_prefix() ? "" : " To try it, add -- -D" + name + "_DIR=" + folder), {}});
    }
    if (!configs.empty() && refused_ == configs.size())
      report_.add({Level::Unchecked, "component-not-found", join(opt_.components, ","),
                   "no package here knows components, so the check was made without.", {}});
    loaded_libraries();
    functions();
    leaks();
    thin_archives();
    old_prefix_in_files();
    places_on_this_machine();
    leftovers();
    headers();
    left_out();
    return std::move(report_);
  }

 private:
  std::vector<PackageConfig> select(std::vector<PackageConfig> all) {
    if (all.empty()) {
      if (auto targets = exported_targets(ws_.prefix()); !targets.empty() && ws_.own_prefix()) {
        broken_ = true;
        report_.unusable.push_back(targets.front().name);
        report_.add({Level::Error, "no-config-file", relative(ws_, targets.front().file),
                     "defines " + targets.front().name + " for consumers, but no <name>Config.cmake or "
                     "<name>-config.cmake was installed, so find_package cannot load it.",
                     {}});
        return {};
      }
      throw CheckStopped("no CMake package was installed, there is no <name>Config.cmake below " +
                         ws_.pretty(ws_.prefix().generic_string()) + (ws_.left_out().empty() ? "" : ". " + left_out_text(ws_.left_out())));
    }
    if (!opt_.packages.empty()) {
      std::vector<PackageConfig> wanted;
      for (const auto& name : opt_.packages) {
        bool hit = false;
        for (auto c : all)
          if (lower(c.name) == lower(name)) {
            c.name = name;  // the user's spelling is what a consumer writes
            wanted.push_back(c);
            hit = true;
          }
        if (!hit) throw CheckStopped("package " + name + " is not in the prefix");
      }
      return wanted;
    }
    return all;
  }

  // Targets of packages that --package does not name. They are loaded if a named
  // one needs them.
  void find_foreign_targets(const std::vector<PackageConfig>& wanted) {
    for (const auto& t : exported_targets(ws_.prefix())) {
      const fs::path folder = t.file.parent_path();
      if (std::none_of(wanted.begin(), wanted.end(), [&](const auto& c) { return c.file.parent_path() == folder; }) && !package_configs(folder).empty())
        foreign_.insert(t.name);
    }
  }

  // Packages that others look for come before those, so that a target is tried
  // with its own package. Another one can hide what that one forgets.
  static std::vector<PackageConfig> parts_first(const std::vector<PackageConfig>& all) {
    std::vector<std::vector<CMakeCommand>> commands(all.size());
    for (size_t i = 0; i < all.size(); ++i)
      for (const auto& p : list_files(all[i].file.parent_path()))
        if (p.extension() == ".cmake" && (p == all[i].file || std::none_of(all.begin(), all.end(), [&](const auto& other) {
              return other.file != all[i].file && is_inside(p, other.file.parent_path()) && is_inside(other.file, all[i].file.parent_path());
            })))
          for (auto& c : parse_cmake(read_file(p))) commands[i].push_back(std::move(c));
    std::vector<PackageConfig> out;
    std::vector<bool> seen(all.size());
    const std::function<void(size_t)> add = [&](size_t i) {
      if (seen[i]) return;
      seen[i] = true;
      std::string component;
      for (size_t k = 0; k < all.size(); ++k)
        if (!seen[k] && std::any_of(commands[i].begin(), commands[i].end(), [&](const auto& c) { return looks_for(c, all[i], all[k], component); })) add(k);
      out.push_back(all[i]);
    };
    for (size_t i = 0; i < all.size(); ++i) add(i);
    return out;
  }

  // Another config file in the same folder carries the folder's name, so this
  // one is probably a helper that the main one includes.
  bool looks_like_helper(const PackageConfig& c) const {
    std::string folder = lower(c.file.parent_path().filename().generic_string());
    if (folder.starts_with(lower(c.name))) return false;
    for (const auto& other : package_configs(c.file.parent_path()))
      if (other.file != c.file && folder.starts_with(lower(other.name))) return true;
    return false;
  }

  // Another package that calls find_package for this one takes it for a package too.
  bool found_by_another(const PackageConfig& pkg) const {
    for (const auto& other : package_configs(ws_.prefix())) {
      if (other.name == pkg.name) continue;
      std::string component;
      for (const auto& c : parse_cmake(read_file(other.file)))
        if (c.name != "include" && looks_for(c, other, pkg, component)) return true;
    }
    return false;
  }

  PackageConfig here(PackageConfig c, const fs::path& rel) const {
    c.file = ws_.prefix() / rel;
    return c;
  }

  // Many config files have one part for the installed package and one for the
  // build folder. A path in the part that is skipped does no harm.
  void leaks() {
    std::set<std::pair<std::string, int>> ran;
    std::set<std::string> files;
    bool traced = false;
    check_leaked_paths(ws_, [&](const fs::path& p, int line) {
      if (!traced)
        for (const auto& [pkg, hint] : loaded_) ran.merge(lab_.executed(pkg, hint));
      traced = true;
      for (const auto& r : ran) files.insert(r.first);
      const std::string file = p.lexically_normal().generic_string();
      if (!files.count(file)) return true;  // loaded in some other way, or not at all
      int start = 0;
      for (const auto& c : parse_cmake(read_file(p)))
        if (c.line <= line) start = c.line;
      return ran.count({file, start}) > 0;
    }, report_);
  }

  // GNU's linker says nothing if such an archive has lost its objects.
  void thin_archives() {
    if (!ws_.own_prefix()) return;
    for (const auto& p : list_files(ws_.prefix()))
      if (p.extension() == ".a" && is_thin_archive(p))
        report_.add({Level::Error, "needs-author-tree", relative(ws_, p),
                     "is a thin archive. It has only the names of object files in the build folder and none of their code.", {}});
  }

  // Nothing here has needed the old path, but somebody who reads the variable or
  // runs that part of the file gets it.
  void old_prefix_in_files() {
    if (!ws_.own_prefix() || opt_.allow_fixed_prefix || interrupted()) return;
    for (const auto& f : report_.findings)
      if (f.kind == "fixed-prefix") return;
    const std::string old = ws_.original_prefix().generic_string();
    for (const auto& p : list_files(ws_.prefix())) {
      if (p.extension() != ".cmake") continue;
      std::vector<std::string> lines;
      for (const auto& l : split_lines(cmake_code(read_file(p))))
        if (mentions_path(l, old) && lines.size() < 3) lines.push_back(replace_all(trim(l), old, "<old prefix>"));
      if (!lines.empty())
        report_.add({Level::Note, "fixed-prefix", relative(ws_, p),
                     "contains the path that was the install prefix when the library was configured. It is wrong after a move.", lines});
    }
  }

  // Maybe the author expects everybody to install that component too.
  void left_out() {
    if (ws_.left_out().empty() || std::none_of(report_.findings.begin(), report_.findings.end(), [](const auto& f) { return f.level == Level::Error; })) return;
    std::vector<std::string> names;
    for (const auto& [name, files] : ws_.left_out()) names.push_back(name);
    report_.add({Level::Unchecked, "component-not-installed", join(names, ", "),
                 left_out_text(ws_.left_out()) + " What the findings miss may be there.", {}});
  }

  // set(ext_DIR "/opt/ext/lib/cmake/ext") before find_dependency(ext). It is only
  // a note, because find_package goes on looking if nothing is there.
  void places_on_this_machine() {
    std::set<fs::path> folders;
    for (const auto& [pkg, hint] : loaded_) folders.insert(pkg.file.parent_path());
    for (const auto& folder : folders) {
      std::set<std::string> asked;
      std::vector<std::tuple<fs::path, std::string, std::string>> places;
      for (const auto& p : list_files(folder)) {
        if (p.extension() != ".cmake") continue;
        for (const auto& c : parse_cmake(read_file(p))) {
          if (c.args.empty()) continue;
          if (c.name == "find_package" || c.name == "find_dependency") asked.insert(c.args[0]);
          if (c.name != "set" || c.args.size() < 2 || !fs::path(c.args[1]).is_absolute()) continue;
          if (!ws_.in_prefix(c.args[1]) && !is_inside(c.args[1], ws_.root())) places.emplace_back(p, c.args[0], c.args[1]);
        }
      }
      for (const auto& [p, name, value] : places)
        if ((name.ends_with("_DIR") && asked.count(name.substr(0, name.size() - 4))) || (name.ends_with("_ROOT") && asked.count(name.substr(0, name.size() - 5))))
          report_.add({Level::Note, "machine-path", relative(ws_, p),
                       "sets " + name + " to a full path outside the package. That folder is probably not there on another machine.", {value}});
    }
  }

  // Every file made by configure_package_config_file has a macro that reads the
  // components, used or not.
  static std::string without_component_macro(std::string text) {
    if (size_t from = text.find("macro(check_required_components"), to = text.find("endmacro()", from);
        from != text.npos && to != text.npos)
      text.erase(from, to - from);
    return text;
  }

  static bool reads_components(const std::string& text) {
    return contains(text, "FIND_COMPONENTS") || contains(text, "FIND_REQUIRED_");
  }

  // True if the config file, or another CMake file in its folder, does.
  static bool folder_reads_components(const PackageConfig& c) {
    for (const auto& p : list_files(c.file.parent_path()))
      if (p.extension() == ".cmake" && reads_components(without_component_macro(read_file(p)))) return true;
    return false;
  }

  // True if the package has nothing to do with components and refuses them all.
  bool refuses_components(PackageConfig c) {
    if (opt_.components.empty() || folder_reads_components(c)) return false;
    c.components = false;
    return lab_.probe(c, names_, false).found || lab_.probe(c, names_, true).found;
  }

  // True if the names given with --components are the reason of the failure.
  bool wrong_components(PackageConfig c, const RunResult& failed) {
    if (opt_.components.empty() || !c.components) return false;
    const std::string text = one_line(failed.output);
    // With a second error, something is wrong inside of a component.
    if (text.find("CMake Error") != text.rfind("CMake Error")) return false;
    if (!contains(text, "it set " + c.name + "_FOUND to FALSE") &&
        !(contains(text, "(message):") && mentions_components(text, c.name)))
      return false;
    c.components = false;
    Probe without = lab_.probe(c, names_, false);
    return without.found || mentions_components(without.run.output, c.name);
  }

  void package(PackageConfig moved) {
    const fs::path rel = moved.file.lexically_relative(ws_.prefix());
    ws_.arrange(Layout::Moved);
    bool hint = false;
    Layout works = Layout::Moved;
    Probe p = lab_.probe(moved, names_, false);
    if (!p.found && refuses_components(moved)) {
      ++refused_;
      moved.components = false;
      p = lab_.probe(moved, names_, false);
    }
    if (!p.found) {
      Probe hinted = lab_.probe(moved, names_, true);
      if (hinted.found) {
        hint = true;
        if (const PackageConfig loader = package_that_places(moved); !loader.name.empty())
          placed_by(loader, moved);
        else if (std::string inner = nested_prefix(rel); !inner.empty())
          report_.add({Level::Note, "nested-prefix", "package " + moved.name,
                       "is in a prefix of its own, <prefix>/" + inner + ". Consumers have to add that folder to "
                       "CMAKE_PREFIX_PATH.", {}});
        else if (const fs::path outer = outer_prefix(moved); !outer.empty())
          throw CheckStopped(ws_.prefix().generic_string() + " is a folder inside of an install. Use --prefix " + outer.generic_string());
        else
          report_.add({Level::Error, "config-not-found", "find_package(" + moved.name + ")",
                     relative(ws_, moved.file) + " is not where find_package looks for \"" + moved.name +
                         "\". It loads only when the consumer sets HINTS or " + moved.name + "_DIR. " + searched_places +
                         (rel.begin()->string() == "lib64" ? " Some systems, and this is one, do not use lib64." : ""),
                     error_lines(ws_, p.run, 3)});
        p = std::move(hinted);
      } else if (looks_like_helper(moved) && !found_by_another(moved)) {
        report_.add({Level::Unchecked, "config-file", relative(ws_, moved.file),
                     "looks like a helper of another package and does not load alone.", {}});
        return;
      } else if (const PackageConfig loader = package_with_component(moved); !loader.name.empty()) {
        if (contains(one_line(p.run.output), "Could not find a package configuration file provided by \"" + moved.name + "\""))
          placed_by(loader, moved);
        else
          report_.add({Level::Note, only_lacks_targets(hinted.run) ? "forgotten-dependency" : "package-broken", "find_package(" + moved.name + ")",
                       "fails, but works by way of " + way(loader) + ".", error_lines(ws_, hinted.run)});
        package(loader);
        return;
      } else if (!retry_package(moved, rel, hinted, p, works)) {
        return;
      }
    }

    // Config files that work like a find module, without targets of their own.
    const auto all = exported_targets(ws_.prefix());
    const bool own = std::any_of(p.targets.begin(), p.targets.end(), [&](const auto& t) { return std::none_of(all.begin(), all.end(), [&](const auto& x) { return x.name == t.name; }); });
    if (!own && moved.target_of_variables.empty() && exported_targets((ws_.prefix() / rel).parent_path()).empty() &&
        !(p.library_variables.empty() && p.include_variables.empty())) {
      moved.target_of_variables = p.library_variables.empty() ? p.include_variables.front().first : p.library_variables.front();
      ws_.arrange(works);
      if (Probe with = lab_.probe(here(moved, rel), names_, hint); with.found || !with.run.ok()) {
        if (!with.found) {  // a target that nobody defines, for example
          p.run = with.run;
          p.targets.push_back({moved.target_of_variables, "INTERFACE_LIBRARY", {}, {}, {}, {}, {}, {}, false, {}});
        } else {
          p = std::move(with);
        }
      }
    }

    tried_.emplace_back(moved.name, rel, p.config);
    if (works == Layout::Moved) loaded_.emplace_back(moved, hint);
    // Where the package loads now decides where its targets are built.
    ws_.arrange(works);
    PackageConfig pkg = here(moved, rel);
    if (works == Layout::Moved) own_version(pkg, p, hint);
    std::set<std::string> loaded;
    for (const auto& t : p.targets) loaded.insert(t.name);
    if (forgets_targets(pkg, loaded) && loaded.empty()) return;
    std::vector<std::string> usable;
    std::vector<ProbedTarget> targets;
    for (auto& t : p.targets) {
      if (foreign_.count(t.name) || !handled_.insert(t.name).second) continue;
      const bool plugin = t.type == "MODULE_LIBRARY", is_program = t.type == "EXECUTABLE";
      if (plugin || is_program) program_or_plugin(t);
      // Many programs have ENABLE_EXPORTS only for the names in a backtrace.
      if (plugin || (is_program && !(t.takes_plugins && (!t.include_dirs.empty() || installs_headers())))) continue;
      report_.types.insert(t.name + " " + t.type);
      for (const auto& f : t.named_files) report_.types.insert(t.name + (shared_file(f) ? " shared file" : " static file"));
      usable.push_back(t.name);
      targets.push_back(std::move(t));
    }
    for (const auto& [name, dirs] : p.include_variables)
      for (const auto& d : dirs) variables_.emplace_back(name, after_move(d, works));
    if (targets.empty()) {
      const bool programs = std::all_of(p.targets.begin(), p.targets.end(), [](const auto& t) { return t.type == "EXECUTABLE" || t.type == "MODULE_LIBRARY"; });
      if (programs)
        report_.add({Level::Unchecked, "no-targets", "package " + moved.name,
                     "loads, but defines no library target of its own, so there was nothing to link.", {}});
      return;
    }

    if (works == Layout::Moved) in_another_project(pkg, usable, hint);
    seen_.insert(seen_.end(), targets.begin(), targets.end());
    auto together = lab_.build(pkg, usable, hint);
    if (together.front().run.ok()) {
      for (size_t i = 0; i < usable.size(); ++i) accept(moved.name, targets[i], together[i], works);
      whole_library(pkg, targets, hint, works);
      return;
    }
    // Those that others link to first, because their mistakes come back in the others.
    std::vector<std::set<std::string>> linked;
    std::vector<size_t> order;
    for (const auto& t : targets) {
      linked.push_back(links_to(t));
      order.push_back(order.size());
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return linked[a].size() < linked[b].size(); });
    for (size_t i : order) {
      if (interrupted()) break;
      ws_.arrange(works);
      auto one = lab_.build(here(moved, rel), {usable[i]}, hint).front();
      if (one.run.ok())
        accept(moved.name, targets[i], one, works);
      else
        target_failed(moved, rel, targets[i], linked[i], one, hint, works);
    }
    ws_.arrange(works);
    whole_library(pkg, targets, hint, works);
  }

  bool installs_headers() const {
    const auto files = list_files(ws_.prefix());
    return std::any_of(files.begin(), files.end(), main_header);
  }

  // The version file for a config file that has none next to it: installed in
  // another folder, or not installed.
  fs::path version_file_elsewhere(const PackageConfig& pkg, const fs::path& folder, const std::string& first, const std::string& second) const {
    const auto configs = package_configs(ws_.prefix());
    auto find = [&](const fs::path& root) {
      for (const auto& p : list_files(root)) {
        const std::string name = p.filename().string();
        if (p.parent_path() == folder || (name != first && name != second && name != pkg.name + "ConfigVersion.cmake" && name != lower(pkg.name) + "-config-version.cmake")) continue;
        // That folder can have another copy of the package.
        if (std::any_of(configs.begin(), configs.end(), [&](const auto& c) { return c.file.parent_path() == p.parent_path(); })) continue;
        if (has_word(cmake_code(read_file(p)), "PACKAGE_VERSION_COMPATIBLE")) return p;
      }
      return fs::path();
    };
    fs::path file = find(ws_.prefix());
    if (file.empty() && ws_.own_prefix()) file = find(ws_.build_now());
    if (file.empty() && ws_.own_prefix()) file = find(ws_.source_now());
    return file;
  }

  // Consumers write find_package(toy 1.2). CMake asks the version file then, and a
  // wrong one refuses even the version that it names.
  void own_version(const PackageConfig& pkg, const Probe& p, bool hint) {
    const fs::path config = ws_.prefix() / p.config, folder = config.parent_path();
    const std::string stem = config.stem().string(), first = stem + "Version.cmake", second = stem + "-version.cmake";
    fs::path file = is_file(folder / second) ? folder / second : folder / first;
    std::string version = p.version;
    const bool ignored = !is_file(file);
    if (ignored) {
      // A file with another name, which nothing in the folder reads.
      const std::string own = letters_only(pkg.name);
      std::string all;
      std::vector<fs::path> candidates;
      std::error_code ec;
      for (const auto& e : fs::directory_iterator(folder, ec)) {
        if (e.path().extension() != ".cmake" || !is_file(e.path())) continue;
        const std::string text = read_file(e.path()), name = letters_only(e.path().stem().string());
        if ((name == own + "version" || name == own + "configversion" || name == own + "versionconfig") && has_word(cmake_code(text), "PACKAGE_VERSION_COMPATIBLE"))
          candidates.push_back(e.path());
        else
          all += text;
      }
      if (candidates.empty()) {
        file = version_file_elsewhere(pkg, folder, first, second);
        if (file.empty()) return;
      } else {
        if (candidates.size() != 1 || contains(all, candidates[0].stem().string())) return;
        file = candidates[0];
      }
      version.clear();
      for (const auto& c : parse_cmake(read_file(file)))
        if (c.name == "set" && c.args.size() == 2 && c.args[0] == "PACKAGE_VERSION") version = c.args[1];
    } else if (contains(read_file(file), "# This is a basic version file for the Config-mode of find_package()")) {
      return;
    }
    const bool not_filled_in = contains(version, "@");
    auto number = [](const std::string& s) {
      return !s.empty() && s.find_first_not_of("0123456789.") == s.npos && s.front() != '.' && s.back() != '.' && !contains(s, "..") && std::count(s.begin(), s.end(), '.') < 4;
    };
    if (not_filled_in || version.empty() || version == "unknown" || contains(version, "$")) version = cache_value(ws_.build_now(), "CMAKE_PROJECT_VERSION");
    if (!number(version)) return;
    PackageConfig asks = pkg;
    asks.version = version;
    const Probe with = lab_.probe(asks, {}, hint);
    if (with.found) return;
    const std::string where = relative(ws_, file);
    report_.add({Level::Error, "version-refused", "find_package(" + pkg.name + " " + version + ")",
                 !is_inside(file, ws_.prefix()) ? "fails. The library has " + file.filename().string() + ", and it was not installed. It has to be next to " + relative(ws_, config) + "."
                 : ignored       ? "fails. The version is in " + where + ", and find_package only looks for " + first + " or " + second + " in <prefix>/" + p.config.parent_path().generic_string() + "."
                 : not_filled_in ? "fails. " + where + " still has " + p.version + " in it. configure_file() would fill that in, install() does not."
                                 : "fails, although that is the version of the package. See " + where + ".",
                 error_lines(ws_, with.run)});
  }

  // Whether the first error of CMake is in a file of the prefix.
  bool in_own_file(const std::string& output) const {
    constexpr std::string_view start = "CMake Error at ";
    const size_t at = output.find(start);
    if (at == output.npos) return false;
    const size_t from = at + start.size();
    const std::string name = fs::path(output.substr(from, output.find(".cmake", from) + 6 - from)).filename().string();
    const auto files = list_files(ws_.prefix());
    return std::any_of(files.begin(), files.end(), [&](const auto& p) { return p.filename() == name; });
  }

  // The small projects enable C and C++ and have no settings. Many others enable
  // only C++, and have settings that a package should leave alone.
  void in_another_project(const PackageConfig& pkg, const std::vector<std::string>& targets, bool hint) {
    const bool c_library = ws_.own_prefix() && cache_value(ws_.build_now(), "CMAKE_CXX_COMPILER").empty();
    OtherProject r = lab_.other_project(pkg, targets, hint, c_library, true, true);
    const bool all_fine = r.run.ok();
    // It can refuse the settings, the second time, or both.
    if (!r.run.ok()) r = lab_.other_project(pkg, targets, hint, c_library, true, false);
    if (!r.run.ok()) r = lab_.other_project(pkg, targets, hint, c_library, false, false);
    const bool loaded = r.run.ok();
    RunResult second = r.run;
    if (loaded && !all_fine) second = lab_.other_project(pkg, {}, hint, c_library, false, true).run;
    if (loaded && !second.ok() && in_own_file(second.output))
      report_.add({Level::Note, "second-find-package", "find_package(" + pkg.name + ")",
                   "works once and fails the second time in the same project. That happens if two parts of a project ask for the package, or a project and another library.",
                   error_lines(ws_, second)});
    if (!loaded && !c_library)
      report_.add({Level::Note, "needs-language", "find_package(" + pkg.name + ")",
                   "fails in a project without C, such as project(app LANGUAGES CXX). With enable_language(C) in the config file it would not.", error_lines(ws_, r.run)});
    for (const auto& [target, file] : r.sources)
      report_.add({Level::Note, "needs-language", "target " + target,
                   "gives its consumers a C file to compile. A project without C, such as project(app LANGUAGES CXX), leaves it out, and CMake does not say so.", {ws_.pretty(file)}});
    std::string code;
    for (const auto& p : list_files(ws_.own_prefix() ? ws_.prefix() : pkg.file.parent_path()))
      if (p.extension() == ".cmake") code += cmake_code(read_file(p)) + "\n";
    auto by_this_package = [&](const std::string& name) {  // and not by one that it looks for
      const std::map<std::string, std::vector<const char*>> commands{{"COMPILE_DEFINITIONS", {"add_definitions", "add_compile_definitions"}},
                                                                     {"COMPILE_OPTIONS", {"add_definitions", "add_compile_options"}},
                                                                     {"INCLUDE_DIRECTORIES", {"include_directories"}},
                                                                     {"LINK_DIRECTORIES", {"link_directories"}},
                                                                     {"LINK_OPTIONS", {"add_link_options"}},
                                                                     {"PROJECT_NAME", {"project"}}};
      const auto it = commands.find(name);
      return has_word(code, name) || (it != commands.end() && std::any_of(it->second.begin(), it->second.end(), [&](const char* c) { return has_word(lower(code), c); }));
    };
    std::vector<std::string> names, evidence;
    for (const auto& [name, before, after] : r.changes) {
      if (!by_this_package(name)) continue;
      names.push_back(name);
      evidence.push_back(ws_.pretty(name + ": \"" + before + "\", then \"" + after + "\""));
    }
    if (!names.empty())
      report_.add({Level::Note, "changes-consumer", "find_package(" + pkg.name + ")",
                   "changes " + join(names, ", ") + " for the whole project of the consumer, also for targets that do not use the library.", evidence});
  }

  // Programs and plugins are not run. CMake checks that they are there only in the files that it exports.
  void program_or_plugin(const ProbedTarget& t) {
    if (t.files.empty() || std::any_of(t.files.begin(), t.files.end(), [](const auto& f) { return fs::path(f).is_relative() || is_file(f) || is_file(f + ".exe"); })) return;
    const std::string file = t.files.front(), old = ws_.original_prefix().generic_string();
    if (is_inside(file, ws_.source()) || is_inside(file, ws_.build())) return;  // a leaked path
    if (ws_.own_prefix() && is_inside(file, old) && is_file(ws_.prefix() / fs::path(file).lexically_relative(old)))
      report_.add({opt_.allow_fixed_prefix ? Level::Note : Level::Error, "fixed-prefix", "target " + t.name,
                   (t.type == "EXECUTABLE" ? "is a program" : "is a plugin") + std::string(" that is only found while the prefix stays at the path given when the library was configured."),
                   {replace_all(file, old, "<old prefix>")}});
    else
      report_.add({Level::Error, "target-broken", "target " + t.name, std::string(t.type == "EXECUTABLE" ? "is a program" : "is a plugin") + ", and its file is not there.", {ws_.pretty(file)}});
  }

  // True for a file of pkg, which can be in the folder of the other package.
  static bool of_package(const fs::path& p, const PackageConfig& pkg, const PackageConfig& other) {
    return pkg.file.parent_path() == other.file.parent_path() ? p == pkg.file : is_inside(p, pkg.file.parent_path());
  }

  // A package can bring another one along and tell find_package where it is.
  // Returns a package that does this for pkg and loads.
  PackageConfig package_that_places(const PackageConfig& pkg) {
    const std::string file = pkg.file.filename().generic_string();
    for (const auto& other : package_configs(ws_.prefix())) {
      if (other.name == pkg.name) continue;
      bool places = false, asks = false, adds_path = false;
      for (const auto& p : list_files(other.file.parent_path())) {
        if (p.extension() != ".cmake" || of_package(p, pkg, other)) continue;
        for (const auto& c : parse_cmake(read_file(p))) {
          if (c.args.empty()) continue;
          const auto has = [&](const char* word) { return std::find(c.args.begin(), c.args.end(), word) != c.args.end(); };
          const bool looks = (c.name == "find_package" || c.name == "find_dependency") && c.args[0] == pkg.name;
          asks = asks || looks;
          adds_path = adds_path || (c.name == "list" && c.args.size() > 1 && c.args[1] == "CMAKE_PREFIX_PATH") || (c.name == "set" && c.args[0] == "CMAKE_PREFIX_PATH");
          places = places || (c.name == "set" && (c.args[0] == pkg.name + "_DIR" || c.args[0] == pkg.name + "_ROOT")) ||
                   (c.name == "include" && c.args[0].ends_with("/" + file)) ||
                   (looks && (has("PATHS") || has("HINTS")));
        }
      }
      if (!places && !(asks && adds_path)) continue;
      const Probe p = lab_.probe(other, names_, false);
      // Or it finds the file and does not want that version.
      if (p.found || mentions_components(one_line(errors_only(p.run.output)), other.name) || mentions_path(p.run.output, pkg.file.generic_string())) return other;
    }
    return package_with_component(pkg);
  }

  // A package that loads pkg, or another file in its folder, if one of its
  // components is asked for, and with nothing else. ask is that component.
  PackageConfig package_with_component(const PackageConfig& pkg) {
    const auto own = exported_targets(pkg.file.parent_path());
    if (own.empty() || !pkg.ask.empty()) return {};
    auto gives_it = [&](const PackageConfig& loader) {
      const Probe p = lab_.probe(loader, names_, false);
      const auto t = std::find_if(p.targets.begin(), p.targets.end(), [&](const auto& x) { return std::any_of(own.begin(), own.end(), [&](const auto& o) { return o.name == x.name; }); });
      // A target that lacks what it links to shows that only when it is used.
      return p.found && t != p.targets.end() && targets_not_found(lab_.build(loader, {t->name}, false).front().run.output).empty();
    };
    for (auto other : package_configs(ws_.prefix())) {
      if (other.name == pkg.name) continue;
      for (const auto& p : list_files(other.file.parent_path())) {
        if (p.extension() != ".cmake" || of_package(p, pkg, other)) continue;
        for (const auto& c : parse_cmake(read_file(p))) {
          std::string component;
          if (!looks_for(c, other, pkg, component)) continue;
          if (component.empty() && part_of(pkg.name, other.name))  // net for toy_net
            component = pkg.name.substr(name_char(pkg.name[other.name.size()]) && pkg.name[other.name.size()] != '_' ? other.name.size() : other.name.size() + 1);
          if (component.empty() || component == other.ask) continue;
          other.ask = component;
          if (!gives_it(other)) continue;
          PackageConfig plain = other;  // maybe it loads every part anyway
          plain.ask.clear();
          plain.components = false;
          return gives_it(plain) ? plain : other;
        }
      }
    }
    return {};
  }

  static std::string way(const PackageConfig& loader) {
    return "package " + loader.name + (loader.ask.empty() ? "" : " with the component " + loader.ask);
  }

  void placed_by(const PackageConfig& loader, const PackageConfig& pkg) {
    report_.add({Level::Note, "config-not-found", "find_package(" + pkg.name + ")",
                 relative(ws_, pkg.file) + " is not where find_package looks, but package " + loader.name +
                     " says where it is. Consumers get it only by way of " + (loader.ask.empty() ? "that package" : way(loader)) + ".", {}});
  }

  // The folder that the user probably meant, if --prefix is a folder in it such as lib.
  fs::path outer_prefix(const PackageConfig& pkg) {
    if (ws_.own_prefix()) return {};
    fs::path dir = ws_.prefix();
    for (int i = 0; i < 3 && dir.has_relative_path(); ++i) {
      const std::string name = dir.filename().generic_string();
      dir = dir.parent_path();
      if (!name.starts_with("lib") && name != "share" && name != "cmake" && i == 0) return {};
      if (lab_.probe(pkg, names_, false, dir).found) return dir;
    }
    return {};
  }

  // Every target that t links to, also by way of others.
  std::set<std::string> links_to(const ProbedTarget& t) const {
    std::set<std::string> out;
    std::vector<std::string> todo = t.links;
    while (!todo.empty()) {
      const std::string name = std::move(todo.back());
      todo.pop_back();
      for (const auto& other : seen_)
        if (other.name == name && name != t.name && out.insert(name).second) todo.insert(todo.end(), other.links.begin(), other.links.end());
    }
    return out;
  }

  // For a/b/lib/cmake/foo/fooConfig.cmake this is a/b, and that is on purpose.
  static std::string nested_prefix(const fs::path& rel) {
    fs::path before;
    for (auto it = rel.begin(); it != rel.end(); ++it) {
      const std::string part = it->string(), next = std::next(it) == rel.end() ? "" : std::next(it)->string();
      if ((part == "lib" || part == "lib64" || part == "share") && next == "cmake") return before.generic_string();
      before /= *it;
    }
    return {};
  }

  // True if the config file, or a file next to it that it includes, has an
  // include() that can lead to the targets file.
  static bool can_include(const PackageConfig& pkg, const std::string& targets_file) {
    std::vector<fs::path> todo{pkg.file};
    for (size_t i = 0; i < todo.size() && i < 20; ++i) {
      const std::string text = read_file(todo[i]);
      if (text.starts_with("# Generated by CMake")) continue;  // a targets file, it includes only its own parts
      for (const auto& c : parse_cmake(text)) {
        if (c.name != "include" || c.args.empty()) continue;
        const std::string name = c.args[0].substr(c.args[0].find_last_of('/') + 1);
        if (name == targets_file || name + ".cmake" == targets_file || contains(name, "$")) return true;
        const fs::path here = replace_all(c.args[0], "${CMAKE_CURRENT_LIST_DIR}", todo[i].parent_path().generic_string());
        const fs::path next = is_file(here) ? here.lexically_normal() : pkg.file.parent_path() / name;
        if (is_file(next) && std::find(todo.begin(), todo.end(), next) == todo.end()) todo.push_back(next);
      }
    }
    return false;
  }

  // The config file loads, but never includes the targets file next to it.
  bool forgets_targets(const PackageConfig& pkg, const std::set<std::string>& loaded) {
    // A package that reads components may load its targets only on request.
    if (!opt_.components.empty() || reads_components(without_component_macro(read_file(pkg.file)))) return false;
    const auto exported = exported_targets(pkg.file.parent_path());
    if (std::any_of(exported.begin(), exported.end(), [&](const auto& t) { return loaded.count(t.name) > 0; }))
      return false;
    const auto configs = package_configs(ws_.prefix());
    std::map<fs::path, bool> included;  // targets file, and if some config file includes it
    for (const auto& t : exported) {
      if (handled_.count(t.name)) continue;
      auto [it, fresh] = included.try_emplace(t.file.filename());
      if (fresh)
        it->second = std::any_of(configs.begin(), configs.end(),
                                 [&](const auto& c) { return c.file.filename() == it->first || can_include(c, it->first.generic_string()); });
      if (it->second) continue;
      report_.unusable.push_back(t.name + " (package " + pkg.name + ")");
      broken_ = true;
      handled_.insert(t.name);
      report_.add({Level::Error, "targets-not-included", "find_package(" + pkg.name + ")",
                   "succeeds, but does not define " + t.name + ". " + relative(ws_, t.file) + " does, and " +
                       pkg.file.filename().generic_string() + " never includes it.",
                   {}});
      return true;
    }
    return false;
  }

  // If something else went wrong first, a missing target can be what follows from it.
  static bool only_lacks_targets(const RunResult& r) {
    const std::string errors = one_line(errors_only(r.output)), first = errors.substr(0, errors.find("CMake Error", 1));
    return !referenced_targets(one_line(r.output)).empty() && (contains(first, "_FOUND to FALSE") || !referenced_targets(first).empty());
  }

  // From "No CMAKE_Fortran_COMPILER could be found" and 'Swift language not
  // supported by "Unix Makefiles" generator'. Empty if the errors begin with another one.
  static std::string language_not_here(const std::string& text) {
    const std::string first = text.substr(0, text.find("CMake Error", text.find("CMake Error") + 1));
    constexpr std::string_view compiler = "No CMAKE_", generator = " language not supported by ";
    if (const size_t at = first.find(compiler), end = first.find("_COMPILER could be found"); at != first.npos && end != first.npos && at < end)
      return first.substr(at + compiler.size(), end - at - compiler.size());
    if (const size_t end = first.find(generator); end != first.npos && end > 0)
      return first.substr(first.rfind(' ', end - 1) + 1, end - first.rfind(' ', end - 1) - 1);
    return {};
  }

  // The package does not load after the move. Finds out where it does load.
  // Returns false if it loads nowhere.
  bool retry_package(const PackageConfig& moved, const fs::path& rel, const Probe& failed, Probe& out,
                     Layout& works) {
    if (const std::string language = language_not_here(one_line(failed.run.output)); !language.empty()) {
      report_.unusable.push_back("package " + moved.name);
      broken_ = true;
      report_.add({Level::Unchecked, "dependency-not-here", "find_package(" + moved.name + ")",
                   "enables the language " + language + ", and CMake finds no compiler for it here, or the generator does not know it.", error_lines(ws_, failed.run, 4)});
      return false;
    }
    if (ws_.own_prefix()) {
      for (Layout l : {Layout::OldPrefix, Layout::AuthorTree}) {
        ws_.arrange(l);
        Probe again = lab_.probe(here(moved, rel), names_, false);
        if (!again.found) continue;
        depends_on_place("package " + moved.name, l, failed.run);
        out = std::move(again);
        works = l;
        return true;
      }
      ws_.arrange(Layout::Moved);
    }
    report_.unusable.push_back("package " + moved.name);
    broken_ = true;
    const std::string text = one_line(failed.run.output);
    const std::string subject = "find_package(" + moved.name + ")";
    auto missing = packages_not_found(failed.run.output, moved.name);
    // CMake stops at the first package, and with QUIET it names none.
    const bool gave_up = contains(text, "it set " + moved.name + "_FOUND to FALSE");
    if (!missing.empty() || gave_up)
      for (const auto& m : packages_asked_for(ws_.prefix() / rel, gave_up))
        if (!find_module_in_source(m).empty() && std::find(missing.begin(), missing.end(), m) == missing.end() &&
            !is_file(fs::path(cache_value(ws_.build_now(), "CMAKE_ROOT")) / "Modules" / ("Find" + m + ".cmake")))
          missing.push_back(m);
    if (missing.empty() && searches_in_vain(moved, rel, failed.run)) return false;
    if (!missing.empty()) {
      const bool module = asks_pkg_config(text);
      for (const auto& m : missing) {
        std::string find_module = find_module_in_source(m);
        if (!find_module.empty())
          report_.add({Level::Error, "find-module-not-installed", subject,
                       "needs package " + m + ". The library finds it with its own " + find_module +
                           ", which was not installed.",
                       gave_up || contains(text, m) ? error_lines(ws_, failed.run) : std::vector<std::string>{}});
        else if (const std::string here = module_in_prefix(m); !here.empty() && contains(text, "By not providing \"Find" + m + ".cmake\""))
          report_.add({Level::Error, "package-broken", subject,
                       "needs package " + m + ". Its module is installed as " + here +
                           ", but the config file does not add that folder to CMAKE_MODULE_PATH.",
                       error_lines(ws_, failed.run)});
        else if (const std::string own = refused_file(m, failed.run.output); !own.empty())
          report_.add({Level::Error, "package-broken", subject,
                       "asks for a version of " + m + " that is not here, and " + own + ", which is installed with it, has another one.",
                       error_lines(ws_, failed.run)});
        else if (const std::string file = module ? pc_file(m, moved.name) : std::string(); !file.empty())
          report_.add({Level::Error, "package-broken", subject, "asks pkg-config for " + m + ". " + file, error_lines(ws_, failed.run, 4)});
        else if (const std::string place = module ? std::string() : installed_config(m); !place.empty())
          report_.add({Level::Error, "package-broken", subject,
                       "asks for package " + m + ", which is installed as " + place + ". CMake does not look there without HINTS or PATHS.", error_lines(ws_, failed.run, 4)});
        else if (const std::string near = module ? std::string() : similar_package(m); !near.empty())
          report_.add({Level::Error, "package-broken", subject,
                       "asks for package " + m + ". The one that is installed with it is called " + near + ".", error_lines(ws_, failed.run, 4)});
        else if (part_of(m, moved.name) && works_without_components(moved, m))
          report_.add({Level::Unchecked, "component-not-found", subject,
                       "does not load with the components " + join(opt_.components, ",") + ". It looks for package " + m + ", which was not installed.",
                       error_lines(ws_, failed.run, 4)});
        else if (const std::string config = !module && part_of(m, moved.name) ? config_in_source(m) : std::string(); !config.empty())
          report_.add({Level::Error, "package-broken", subject,
                       "asks for package " + m + ". The source has " + config + " for it, but it was not installed.", error_lines(ws_, failed.run, 4)});
        else if (built_with(m, failed.run.output))
          report_.add({Level::Error, "package-broken", subject,
                       "asks for a version that is not here, but the library itself was built with another version of " + m + ".",
                       error_lines(ws_, failed.run)});
        else
          report_.add({Level::Unchecked, "dependency-not-here", subject,
                       "asks for package " + m + ", and CMake finds none that fits on this machine. Install it, or "
                       "pass its location after --.",
                       error_lines(ws_, failed.run, 4)});
      }
      return false;
    }
    if (wrong_components(moved, failed.run)) {
      report_.add({Level::Unchecked, "component-not-found", subject,
                   "does not load with the components " + join(opt_.components, ",") + ".", error_lines(ws_, failed.run)});
      return false;
    }
    if (opt_.components.empty() && mentions_components(text, moved.name)) {
      report_.add({Level::Unchecked, "needs-components", subject,
                   "seems to need components. Name them with --components.", error_lines(ws_, failed.run)});
      return false;
    }
    if (failed.run.ok() || contains(text, "Could not find a package configuration file provided by \"" + moved.name)) {
      report_.add({Level::Error, "config-not-found", subject,
                   relative(ws_, moved.file) + " is installed, but find_package cannot load it even when " +
                       moved.name + "_DIR points at its folder. CMake looks for " + moved.name + "Config.cmake or " +
                       lower(moved.name) + "-config.cmake, with that spelling.",
                   error_lines(ws_, failed.run, 4)});
      return false;
    }
    if (const auto targets = referenced_targets(text); only_lacks_targets(failed.run)) {
      const std::string where = where_defined(targets.front(), ws_.prefix() / rel);
      const std::string other = defining_package(targets.front(), ws_.prefix() / rel);
      if (!other.empty() && folder_asks_for(moved, other)) {
        const auto always = packages_asked_for(ws_.prefix() / rel, false);
        const bool late = std::find(always.begin(), always.end(), other) != always.end();
        if (!late && folder_reads_components(moved))
          report_.add({Level::Unchecked, "needs-components", subject,
                       "needs " + join(targets, ", ") + ", and looks for package " + other + ", which defines it, only if a component is asked for. Name it with --components.",
                       error_lines(ws_, failed.run)});
        else
          report_.add({Level::Error, "forgotten-dependency", subject,
                       "fails, because its targets need " + join(targets, ", ") + ". Package " + other + " defines it, and the config file looks for package " + other +
                           (late ? " too late, after it has loaded the targets." : " only under a condition that is not met here."),
                       error_lines(ws_, failed.run)});
        return false;
      }
      report_.add({Level::Error, "forgotten-dependency", subject,
                   "fails, because its targets need " + join(targets, ", ") + (where.empty() ? ", and the package config never finds that. " + advice(targets.front()) : ". " + where),
                   error_lines(ws_, failed.run)});
      return false;
    }
    const bool refused = contains(text, "that is compatible with requested version \"\"");
    report_.add({Level::Error, "package-broken", subject,
                 refused ? "finds " + relative(ws_, moved.file) + ", but its version file refuses, although the consumer asks for no version."
                         : "fails while loading " + relative(ws_, moved.file) + ".",
                 error_lines(ws_, failed.run)});
    return false;
  }

  // The names that find_library(variable NAMES a b HINTS ...) and the like look
  // for in the CMake files next to the config file. The first one is the command.
  std::vector<std::string> sought_by(const fs::path& config, const std::string& variable) const {
    for (const auto& p : list_files(config.parent_path())) {
      if (p.extension() != ".cmake") continue;
      for (const auto& c : parse_cmake(read_file(p))) {
        if ((c.name != "find_library" && c.name != "find_path" && c.name != "find_file" && c.name != "find_program") || c.args.size() < 2 || c.args[0] != variable) continue;
        std::vector<std::string> out{c.name};
        for (size_t i = 1; i < c.args.size(); ++i) {
          const std::string& a = c.args[i];
          if (a == "NAMES") continue;
          if (a == "HINTS" || a == "PATHS" || a == "PATH_SUFFIXES" || a == "DOC" || a == "REQUIRED" || a == "ENV" || a == "VALIDATOR" || a == "REGISTRY_VIEW" || a.starts_with("NO_") || a == "NAMES_PER_DIR") break;
          out.push_back(a);
        }
        return out;
      }
    }
    return {};
  }

  // Why such a call does not find a file of the library itself, or an empty
  // string if it can be somebody else's.
  std::string own_file_sought(const std::vector<std::string>& sought, const std::string& package) const {
    auto stem = [](const fs::path& p) {
      std::string s = library_name(p);
      s = s.substr(0, s.find_last_of('.'));
      return s.starts_with("lib") ? s.substr(3) : s;
    };
    auto library = [](const fs::path& p) { return p.extension() == ".a" || p.extension() == ".so" || contains(p.filename().string(), ".so.") || p.extension() == ".dylib" || p.extension() == ".lib"; };
    for (size_t i = 1; i < sought.size(); ++i) {
      const std::string& n = sought[i];
      if (sought[0] == "find_library") {
        for (const auto& p : list_files(ws_.prefix()))
          if (library(p) && (stem(p) == n || p.filename() == n)) return relative(ws_, p) + " is there, and the call does not look in that folder.";
        if (ws_.own_prefix())
          for (const auto& p : list_files(ws_.build_now()))
            if (library(p) && (stem(p) == n || p.filename() == n)) return "The build makes " + p.filename().string() + ", and it was not installed.";
        for (const auto& p : list_files(ws_.prefix()))
          if (const std::string s = stem(p); library(p) && (letters_only(s) == letters_only(n) || (s.size() > 2 && (same_but_ending(s, n) || (lower(n).starts_with(lower(package)) && n.size() <= s.size() + 2 && n.starts_with(s))))))
            return "The installed library is " + relative(ws_, p) + ".";
        if (n == package || part_of(n, package)) return "No library of that name was installed.";
      } else if (sought[0] != "find_program") {
        for (const auto& p : list_files(ws_.prefix()))
          if (same_or_below(p.generic_string(), n)) return relative(ws_, p) + " is there, and the call does not look in that folder.";
        if (ws_.own_prefix())
          for (const auto& p : list_files(ws_.source_now()))
            if (const fs::path rel = p.lexically_relative(ws_.source_now()); same_or_below(rel.generic_string(), n) && !third_party(rel))
              return "<source>/" + rel.generic_string() + " was not installed.";
        const fs::path first = *fs::path(n).begin();
        if (lower(first.stem().string()) == lower(package)) return "No file of that name was installed.";
      }
    }
    return {};
  }

  // find_package_handle_standard_args(toy ... TOY_LIBRARY EXT_LIBRARY) names the
  // variables that find_library and the like left empty. Returns false if the
  // package failed in another way.
  bool searches_in_vain(const PackageConfig& moved, const fs::path& rel, const RunResult& failed) {
    const std::string text = one_line(failed.output);
    std::vector<std::string> variables;
    if (const size_t at = text.find("Could NOT find " + moved.name + " (missing: "); at != text.npos) {
      const size_t from = at + moved.name.size() + 26;
      std::istringstream words(text.substr(from, text.find(')', from) - from));
      for (std::string w; words >> w;) variables.push_back(w);
    }
    constexpr std::string_view key = "Could not find ";
    for (size_t at = 0; (at = text.find(key, at)) != text.npos;) {
      at += key.size();
      const std::string word = text.substr(at, text.find(' ', at) - at);
      if (text.compare(at + word.size(), 21, " using the following ") == 0) variables.push_back(word);
    }
    if (variables.empty()) return false;
    const std::string subject = "find_package(" + moved.name + ")";
    const auto evidence = error_lines(ws_, failed, 4);
    if (std::all_of(variables.begin(), variables.end(), [&](const auto& v) { return std::find(opt_.components.begin(), opt_.components.end(), v) != opt_.components.end(); })) {
      report_.add({Level::Unchecked, "component-not-found", subject, "does not load with the components " + join(opt_.components, ",") + ".", evidence});
      return true;
    }
    std::vector<std::string> foreign;
    bool known = true;
    for (const auto& v : variables) {
      const auto sought = sought_by(ws_.prefix() / rel, v);
      if (sought.empty() || contains(join(sought, " "), "$")) {
        // Only the name of the variable is left to tell whose file it is.
        if (sought.empty() || v == moved.name || part_of(v, moved.name))
          known = false;
        else
          foreign.push_back(v);
        continue;
      }
      const std::string names = join({sought.begin() + 1, sought.end()}, " or ");
      if (const std::string why = own_file_sought(sought, moved.name); !why.empty()) {
        report_.add({Level::Error, "package-broken", subject, "calls " + sought[0] + "(" + v + ") for " + names + " and does not find it. " + why, evidence});
        return true;
      }
      foreign.push_back(names);
    }
    if (!known) return false;
    report_.add({Level::Unchecked, "dependency-not-here", subject, "looks for " + join(foreign, ", ") + ", which CMake does not find on this machine. Install it, or pass its location after --.", evidence});
    return true;
  }

  // Another package here whose files define the target, or an empty string.
  std::string defining_package(const std::string& target, const fs::path& config) const {
    for (const auto& t : exported_targets(ws_.prefix()))
      if (t.name == target && t.file.parent_path() != config.parent_path())
        for (const auto& c : package_configs(t.file.parent_path()))
          if (c.file.parent_path() == t.file.parent_path()) return c.name;
    return {};
  }

  // True if a CMake file of the package has a call that looks for the other one.
  static bool folder_asks_for(const PackageConfig& pkg, const std::string& other) {
    for (const auto& p : list_files(pkg.file.parent_path()))
      if (p.extension() == ".cmake")
        for (const auto& c : parse_cmake(read_file(p)))
          if ((c.name == "find_package" || c.name == "find_dependency") && !c.args.empty() && c.args[0] == other) return true;
    return false;
  }

  // What the author has to add if an installed file defines the target, or an empty string.
  std::string where_defined(const std::string& target, const fs::path& config) const {
    for (const auto& t : exported_targets(ws_.prefix())) {
      if (t.name != target) continue;
      if (const std::string other = defining_package(target, config); !other.empty())
        return "Package " + other + " defines it, so a find_dependency(" + other + ") call is probably missing.";
      return relative(ws_, t.file) + " defines it, and the config file has to include that file first.";
    }
    return {};
  }

  // The config file of a package that the library installs too, if CMake says
  // that it has considered it and not accepted it.
  std::string refused_file(const std::string& dependency, const std::string& output) const {
    if (!ws_.own_prefix() || asks_pkg_config(one_line(output))) return {};
    for (const auto& c : package_configs(ws_.prefix()))
      if (lower(c.name) == lower(dependency) && mentions_path(output, c.file.generic_string())) return relative(ws_, c.file);
    return {};
  }

  // The config file of a package that the library installs.
  std::string installed_config(const std::string& name) const {
    if (ws_.own_prefix())
      for (const auto& c : package_configs(ws_.prefix()))
        if (c.name == name) return relative(ws_, c.file);
    return {};
  }

  // A package that the library installs, with nearly the same name.
  std::string similar_package(const std::string& name) const {
    if (!ws_.own_prefix() || is_file(fs::path(cache_value(ws_.build_now(), "CMAKE_ROOT")) / "Modules" / ("Find" + name + ".cmake"))) return {};
    for (const auto& c : package_configs(ws_.prefix()))
      if (c.name != name && letters_only(c.name) == letters_only(name)) return c.name;
    return {};
  }

  // True if a component that the user named is the only reason to look for it.
  bool works_without_components(PackageConfig pkg, const std::string& wanted) {
    if (!pkg.components || std::none_of(opt_.components.begin(), opt_.components.end(), [&](const auto& c) { return contains(lower(wanted), lower(c)); })) return false;
    pkg.components = false;
    return lab_.probe(pkg, names_, false).found;
  }

  // The config file of a package in the source, or what it is made from.
  std::string config_in_source(const std::string& package) const {
    if (!ws_.own_prefix()) return {};
    for (const auto& p : list_files(ws_.source_now())) {
      std::string file = p.filename().generic_string();
      if (file.ends_with(".in")) file.resize(file.size() - 3);
      if (file != package + "Config.cmake" && file != lower(package) + "-config.cmake") continue;
      if (const fs::path rel = p.lexically_relative(ws_.source_now()); !third_party(rel)) return "<source>/" + rel.generic_string();
    }
    return {};
  }

  // Where the pkg-config file of the library itself is, if a config file asks
  // for it and pkg-config does not see it. Empty if it may be somebody else's.
  std::string pc_file(const std::string& module, const std::string& package) const {
    for (const auto& p : list_files(ws_.prefix()))
      if (p.filename() == module + ".pc") {
        const std::string folder = p.parent_path().filename().generic_string();
        return folder == "pkgconfig" ? "It does not accept " + relative(ws_, p) + "." : relative(ws_, p) + " is not where pkg-config looks. That is lib/pkgconfig or share/pkgconfig.";
      }
    const auto configs = package_configs(ws_.prefix());
    if (!ws_.own_prefix() || (module != package && std::none_of(configs.begin(), configs.end(), [&](const auto& c) { return part_of(module, c.name); }))) return {};
    for (const auto& p : list_files(ws_.source_now()))
      if (const fs::path rel = p.lexically_relative(ws_.source_now()); !third_party(rel) && (p.filename() == module + ".pc" || p.filename() == module + ".pc.in"))
        return "<source>/" + rel.generic_string() + " was not installed.";
    return module == package || !installed_config(module).empty() ? "The library installs that package without a " + module + ".pc." : std::string();
  }

  // True if CMake refused the same copy of the dependency that the library found.
  bool built_with(const std::string& dependency, const std::string& output) const {
    if (!ws_.own_prefix()) return false;
    const std::string dir = cache_value(ws_.build_now(), dependency + "_DIR");
    return !dir.empty() && !dir.ends_with("-NOTFOUND") && mentions_path(output, dir);
  }

  // Targets in the package's folder that it did not load.
  std::vector<std::string> not_loaded(const PackageConfig& pkg) const {
    std::vector<std::string> out;
    if (!folder_reads_components(pkg)) return out;
    for (const auto& t : exported_targets(pkg.file.parent_path()))
      if (!handled_.count(t.name)) out.push_back(t.name);
    return out;
  }

  std::vector<std::string> installed_libraries() const {
    std::vector<std::string> out;
    for (const auto& p : list_files(ws_.prefix())) {
      const std::string e = p.extension().string();
      if (e == ".a" || e == ".so" || e == ".dylib" || e == ".lib") out.push_back(p.generic_string());
    }
    return out;
  }

  // Static libraries that these ones link to in the author's build, and that were
  // not installed.
  std::vector<std::string> left_in_build(const std::vector<std::string>& files) const {
    std::vector<std::string> out;
    if (!ws_.own_prefix()) return out;
    std::set<std::string> installed, names;
    for (const auto& f : files) names.insert(library_name(f));
    const auto behind = libraries_behind(ws_, names);
    for (const auto& p : list_files(ws_.prefix())) installed.insert(p.filename().string());
    for (const auto& p : list_files(ws_.build_now()))
      if ((p.extension() == ".a" || p.extension() == ".lib") && behind.count(p.filename().string()) && !installed.count(p.filename().string())) out.push_back(p.generic_string());
    return out;
  }

  // A library to look at: that of a target, or a file that the target names.
  struct Library {
    const ProbedTarget* target;
    std::string file;  // empty for the target's own
    bool shared;
  };

  static bool shared_file(const std::string& file) { return !file.ends_with(".a"); }

  std::vector<Library> libraries_of(const PackageConfig& pkg, const std::vector<ProbedTarget>& targets) const {
    std::vector<Library> own, named;
    std::set<fs::path> files;
    for (const auto& t : targets) {
      const bool shared = t.type == "SHARED_LIBRARY";
      if ((t.type != "STATIC_LIBRARY" && !(kSharedToo && shared)) || !accepted_.count(t.name)) continue;
      std::vector<std::string> here = t.files;
      std::erase_if(here, [](const auto& f) { return !is_file(f); });
      if (here.empty()) continue;  // it needs the old prefix, and that has been reported
      own.push_back({&t, {}, shared});
      for (const auto& f : here) files.insert(real_path(f));
    }
    // Those that others link to first, because their mistakes come back in the others.
    std::stable_sort(own.begin(), own.end(), [&](const auto& a, const auto& b) { return links_to(*a.target).size() < links_to(*b.target).size(); });
    // The last file that a target names first, for the same reason.
    for (const auto& t : targets)
      for (auto it = t.named_files.rbegin(); it != t.named_files.rend(); ++it) {
        const std::string& f = *it;
        if (!accepted_.count(t.name) || !is_file(f) || files.count(real_path(f)) || (shared_file(f) && !kSharedToo)) continue;
        // In a prefix that packages share it can belong to another one.
        if (!ws_.own_prefix() && !contains(lower(fs::path(f).filename().generic_string()), lower(pkg.name))) continue;
        named.push_back({&t, f, shared_file(f)});
      }
    named.insert(named.end(), own.begin(), own.end());
    return named;
  }

  static ConsumerLab::Whole static_files(const ProbedTarget& t) {
    ConsumerLab::Whole out = t.named_files;
    std::erase_if(out, shared_file);
    return out;
  }

  // GNU's linker reads each library once, so one that needs another has to come
  // first. Returns the symbols that are not found because this one comes too late.
  std::vector<std::string> wrong_order(const PackageConfig& pkg, const Library& library, bool hint) {
    const ProbedTarget& t = *library.target;
    const ConsumerLab::Whole all = static_files(t);
    if (library.file.empty() || library.shared || t.link_items.empty() || library.file == all.front()) return {};
    if (kAppleLinker) return {};  // it goes back
    auto symbols = undefined_symbols(lab_.build_in_place(pkg, t, {library.file}, hint).output);
    if (symbols.empty()) return {};
    const auto left = undefined_symbols(lab_.build(pkg, {t.name}, hint, {all}).front().run.output);
    auto nowhere = [&](const std::string& s) { return std::find(left.begin(), left.end(), s) != left.end(); };
    std::erase_if(symbols, nowhere);
    if (symbols.empty()) return {};
    // If one before it needs this one too, no order is right, and consumers may
    // never notice it.
    ProbedTarget first = t;
    std::erase(first.link_items, library.file);
    first.link_items.insert(first.link_items.begin(), library.file);
    auto needs = [&](const ProbedTarget& order, const std::string& one, const std::string& other) {
      auto lacks = undefined_symbols(lab_.build_in_place(pkg, order, {one}, hint, other).output);
      std::erase_if(lacks, nowhere);
      return !lacks.empty();
    };
    const bool circle = std::any_of(all.begin(), std::find(all.begin(), all.end(), library.file), [&](const std::string& f) {
      return needs(first, library.file, f) && needs(t, f, library.file);
    });
    const std::vector<std::string> all_symbols = symbols;
    if (symbols.size() > 5) symbols.resize(5);
    std::vector<std::string> order;
    for (const auto& f : all) order.push_back(relative(ws_, f));
    report_.add({circle ? Level::Note : Level::Error, "undefined-symbols", "target " + t.name,
                 "names " + relative(ws_, library.file) + " after a library that it needs" + (circle ? ", and that one needs it too" : "") + ". The linker goes through them once, in this order: " + join(order, ", ") + ".", symbols});
    return all_symbols;
  }

  // An empty program takes nothing out of a static library, so its undefined
  // symbols stay hidden. This links every object of the library.
  void whole_library(const PackageConfig& pkg, const std::vector<ProbedTarget>& targets, bool hint, Layout works) {
    const std::vector<Library> libraries = libraries_of(pkg, targets);
    if (libraries.empty()) return;
    auto what = [](const Library& l) { return ConsumerLab::Whole{l.file.empty() ? l.target->name : l.file}; };
    std::vector<std::string> names;
    std::vector<ConsumerLab::Whole> all_whole;
    for (const auto& l : libraries) {
      names.push_back(l.target->name);
      all_whole.push_back(what(l));
    }
    auto all = lab_.build(pkg, names, hint, all_whole);
    std::map<std::string, std::vector<std::string>> disordered;  // symbols by target
    for (const auto& l : libraries)
      if (!disordered.count(l.target->name))
        if (auto symbols = wrong_order(pkg, l, hint); !symbols.empty()) disordered[l.target->name] = std::move(symbols);
    if (all.front().run.ok()) {
      c_programs(pkg, libraries, hint, works);
      return;
    }
    std::map<std::string, std::set<std::string>> blamed;  // symbols, by the target or file that lacks them
    for (const auto& library : libraries) {
      if (interrupted()) return;
      const ProbedTarget& self = *library.target;
      const std::string& n = self.name;
      const bool shared = library.shared;
      const std::string id = what(library).front();
      const ConsumerLab::Whole whole = disordered.count(n) && !library.file.empty() && !shared ? static_files(self) : what(library);
      if (blamed.count(id)) continue;  // two targets name the same file
      const RunResult one = libraries.size() == 1 && whole == all_whole.front() ? all.front().run : lab_.build(pkg, {n}, hint, {whole}).front().run;
      const auto own = !shared ? std::vector<std::string>() : library.file.empty() ? self.files : std::vector<std::string>{library.file};
      const std::string which = library.file.empty() ? "" : relative(ws_, library.file);
      const std::string does = which.empty() ? "" : "names " + which + ", which ";
      needed_by_shared(one, pkg, n, whole, hint, works);
      auto symbols = undefined_symbols(without_other_libraries(one.output, own));
      if (symbols.empty()) {
        if (shared || !undefined_symbols(one.output).empty()) continue;
        if (later_.count(n)) continue;  // it does not link here at all, and that has been reported
        // A library with its own main() is no reason to say something.
        if (!one.ok() && !contains(one.output, "multiple definition") && !contains(one.output, "duplicate symbol") && !contains(one.output, "LNK2005"))
          report_.add({Level::Unchecked, "undefined-symbols", "target " + n,
                       does + "cannot be linked with all of its objects, so symbols that nobody defines would not show.", linker_lines(one)});
        continue;
      }
      if (const auto known = disordered.find(n); known != disordered.end())
        std::erase_if(symbols, [&](const std::string& s) { return std::find(known->second.begin(), known->second.end(), s) != known->second.end(); });
      // The linker says which file needs the symbol.
      if (!library.file.empty())
        std::erase_if(symbols, [&](const std::string& s) {
          const auto from = archives_that_need(one.output, s);
          return !from.empty() && std::find(from.begin(), from.end(), library.file) == from.end() &&
                 std::any_of(from.begin(), from.end(), [&](const auto& f) { return std::find(self.named_files.begin(), self.named_files.end(), f) != self.named_files.end(); });
        });
      // A library that it links to has the same mistake.
      std::set<std::string> below = links_to(self);
      below.insert(self.named_files.begin(), self.named_files.end());
      below.erase(id);
      std::erase_if(symbols, [&](const std::string& s) {
        return std::any_of(blamed.begin(), blamed.end(), [&](const auto& b) { return below.count(b.first) && b.second.count(s); });
      });
      if (symbols.empty()) continue;
      // CMake exports that a library has Fortran in it, for example. It helps only
      // consumers that use the language too.
      std::vector<std::string> languages = library.file.empty() ? self.languages : std::vector<std::string>();
      std::erase_if(languages, [](const auto& l) { return l == "C" || l == "CXX" || l == "ASM"; });
      if (!languages.empty()) {
        const auto with = lab_.build(pkg, {n}, hint, {whole}, {}, "enable_language(" + join(languages, " ") + ")\n").front().run;
        const auto left = undefined_symbols(without_other_libraries(with.output, own));
        const size_t before = symbols.size();
        if (with.ok() || !left.empty()) std::erase_if(symbols, [&](const std::string& s) { return std::find(left.begin(), left.end(), s) == left.end(); });
        if (symbols.size() < before)
          report_.add({Level::Note, "undefined-symbols", "target " + n,
                       "needs the libraries of " + join(languages, ", ") + ". A consumer gets them only with enable_language(" + join(languages, " ") + ").", {}});
      }
      if (symbols.empty()) continue;
      // Some libraries are cut in two on purpose: the outer one links to this
      // one and defines what it lacks.
      std::vector<std::string> outer, reached{n};
      ConsumerLab::Whole with_outer = whole;
      auto add_outer = [&](const ProbedTarget& t) {
        reached.push_back(t.name);
        outer.push_back(t.name);
        if (t.type == "STATIC_LIBRARY") with_outer.push_back(t.name);
      };
      const std::vector<std::string> files = library.file.empty() ? self.files : std::vector<std::string>{library.file};
      for (const auto& t : targets)
        if (t.name != n && std::any_of(t.named_files.begin(), t.named_files.end(), [&](const auto& f) { return std::find(files.begin(), files.end(), f) != files.end(); }))
          add_outer(t);
      for (size_t i = 0; i < reached.size(); ++i)
        for (const auto& t : targets)
          if (std::find(t.links.begin(), t.links.end(), reached[i]) != t.links.end() &&
              std::find(reached.begin(), reached.end(), t.name) == reached.end())
            add_outer(t);
      std::vector<std::string> split;
      // The second time with every object of the outer ones, because the linker
      // reads each library once and can come too late to one it needs again.
      for (const auto& w : {whole, with_outer}) {
        if (outer.empty() || symbols.empty()) break;
        auto together = lab_.build(pkg, {n}, hint, {w}, outer).front().run;
        auto left = undefined_symbols(without_other_libraries(together.output, own));
        const bool clear = together.ok() || !left.empty();  // otherwise the link failed for another reason
        std::erase_if(symbols, [&](const std::string& s) {
          if (!clear || std::find(left.begin(), left.end(), s) != left.end()) return false;
          split.push_back(s);
          return true;
        });
        if (with_outer == whole) break;
      }
      if (!split.empty()) {
        if (split.size() > 5) split.resize(5);
        report_.add({Level::Note, "undefined-symbols", "target " + n,
                     does + "does not link alone, but works together with " + join(outer, ", ") +
                         (outer.size() == 1 ? ", which links to it." : ", which link to it."), split});
      }
      // The library of a component that was not loaded can be the other half.
      if (!symbols.empty() && !not_loaded(pkg).empty()) {
        auto together = lab_.build(pkg, {n}, hint, {whole}, installed_libraries()).front().run;
        auto left = undefined_symbols(without_other_libraries(together.output, own));
        std::vector<std::string> found;
        if (together.ok() || !left.empty())
          std::erase_if(symbols, [&](const std::string& s) {
            if (std::find(left.begin(), left.end(), s) != left.end()) return false;
            found.push_back(s);
            return true;
          });
        if (found.size() > 5) found.resize(5);
        if (!found.empty())
          report_.add({Level::Note, "undefined-symbols", "target " + n,
                       does + "does not link alone. Another installed library defines what it lacks, and the package gives " +
                           join(not_loaded(pkg), ", ") + " only on request.", found});
      }
      // A symbol the public headers declare is more likely a hook that the user
      // has to write.
      std::vector<std::string> hooks;
      std::erase_if(symbols, [&](const std::string& s) {
        if (!named_in_headers(ws_, commands_, s)) return false;
        hooks.push_back(s);
        return true;
      });
      if (!hooks.empty()) {
        // Another library in the same prefix may define them after all.
        auto together = lab_.build(pkg, {n}, hint, {whole}, installed_libraries()).front().run;
        auto left = undefined_symbols(without_other_libraries(together.output, own));
        const bool clear = together.ok() || !left.empty();
        std::erase_if(hooks, [&](const std::string& s) {
          if (!clear || std::find(left.begin(), left.end(), s) != left.end()) return false;
          symbols.push_back(s);
          return true;
        });
        // Or a library that this one links to in the author's build, and that was not installed.
        if (const auto built = left_in_build(files); !hooks.empty() && !built.empty()) {
          together = lab_.build(pkg, {n}, hint, {whole}, built).front().run;
          left = undefined_symbols(without_other_libraries(together.output, own));
          const bool links = together.ok() || !left.empty();
          std::erase_if(hooks, [&](const std::string& s) {
            if (!links || std::find(left.begin(), left.end(), s) != left.end()) return false;
            symbols.push_back(s);
            return true;
          });
        }
      }
      if (!hooks.empty())
        report_.add({Level::Note, "undefined-symbols", "target " + n,
                     does + "expects the program to define what its headers declare.", hooks});
      if (symbols.empty()) continue;
      blamed[id].insert(symbols.begin(), symbols.end());
      const size_t count = symbols.size();
      if (count > 5) symbols.resize(5);
      report_.add({Level::Error, "undefined-symbols", "target " + n,
                   (which.empty() ? "is a " : "names " + which + ", a ") + std::string(shared ? "shared" : "static") + " library that uses " + std::to_string(count) +
                       (count == 1 ? " symbol" : " symbols") + " neither it nor the libraries " + (which.empty() ? "it links to" : "that the target links to") + " define. " +
                       (shared ? "It was probably not linked to a library that it needs." : "A private dependency is probably missing from the package."),
                   symbols});
    }
  }

  // Everything so far was linked as C++, and that adds the C++ runtime and libm.
  // A C library is there for C programs, which do not get them by themselves.
  void c_programs(const PackageConfig& pkg, const std::vector<Library>& libraries, bool hint, Layout works) {
    for (const auto& l : libraries) {
      const ProbedTarget& t = *l.target;
      if ((!l.file.empty() && pkg.target_of_variables.empty()) || interrupted()) continue;
      const std::vector<std::string> files = l.file.empty() ? t.files : std::vector<std::string>{l.file};
      auto is_c = [](const auto& x) { return x == "C" || x == "ASM"; };
      bool c = !t.languages.empty() && std::all_of(t.languages.begin(), t.languages.end(), is_c);
      std::string header;  // of a C++ library, but for C programs too
      if (t.languages.empty() && ws_.own_prefix()) {
        std::set<std::string> names;
        for (const auto& f : files) names.insert(library_name(f));
        const auto sources = library_sources(ws_, &names);
        const auto other = [](const fs::path& s) {
          const std::string e = s.extension().string();
          return e == ".C" || e == ".cc" || e == ".cpp" || e == ".cxx" || e == ".c++" || e == ".f" || e == ".F" || e == ".f90" || e == ".F90" || e == ".cu" || e == ".m" || e == ".mm";
        };
        c = std::any_of(sources.begin(), sources.end(), [](const auto& s) { return s.extension() == ".c"; }) && std::none_of(sources.begin(), sources.end(), other);
        if (!c && !l.shared) header = c_header(sources);
      }
      if (!c && header.empty()) continue;
      const TargetBuild b = lab_.build_c(pkg, t.name, hint, {l.file.empty() ? t.name : l.file});
      if (!b.compile_command.empty() && c) {
        auto command = compile_flags(b.compile_command);
        for (auto& a : command) a = after_move(a, works);
        if (std::find(c_commands_.begin(), c_commands_.end(), command) == c_commands_.end()) c_commands_.push_back(std::move(command));
      }
      auto symbols = undefined_symbols(without_other_libraries(b.run.output, l.shared ? files : std::vector<std::string>()));
      if (symbols.empty()) continue;
      const size_t count = symbols.size();
      if (count > 5) symbols.resize(5);
      if (c)
        report_.add({Level::Error, "undefined-symbols", "target " + t.name,
                     "is a C library, and a C program that links to it lacks " + std::to_string(count) + (count == 1 ? " symbol" : " symbols") +
                         ". A C++ program gets " + (count == 1 ? "it" : "them") + " from a library that its linker adds, such as libm.", symbols});
      else
        report_.add({Level::Note, "undefined-symbols", "target " + t.name,
                     "has C++ in it, and the package does not say so. C programs can include " + header + ", but their linker leaves out the C++ runtime. "
                     "Exported targets have IMPORTED_LINK_INTERFACE_LANGUAGES for that.", symbols});
    }
  }

  // An installed header for C programs that one of the source files includes.
  std::string c_header(const std::set<fs::path>& sources) const {
    std::vector<fs::path> installed;
    for (const auto& p : list_files(ws_.prefix()))
      if (header_for_c(ws_, p)) installed.push_back(p);
    for (const auto& s : sources)
      if (is_inside(s, ws_.source()) && !installed.empty())
        for (const auto& i : include_lines(read_file(ws_.source_now() / s.lexically_relative(ws_.source()))))
          for (const auto& p : installed)
            if (same_or_below(p.generic_string(), without_dots(i.name))) return relative(ws_, p);
    return {};
  }

  // The linker follows what a shared library needs, and it does not always know
  // where that is.
  void needed_by_shared(const RunResult& r, const PackageConfig& pkg, const std::string& target, const ConsumerLab::Whole& whole, bool hint, Layout works) {
    std::vector<NeededLibrary> still;  // not found at the old path either
    bool tried = false;
    const fs::path rel = pkg.file.lexically_relative(ws_.prefix());
    for (const auto& n : needed_libraries(r.output)) {
      if (!ws_.in_prefix(n.by)) continue;  // a dependency's own
      const std::string subject = relative(ws_, is_inside(n.by, ws_.prefix()) ? fs::path(n.by) : real_path(n.by));
      auto find = [&](const fs::path& root) {
        for (const auto& p : list_files(root))
          if (p.filename() == n.name) return p.lexically_relative(root).generic_string();
        return std::string();
      };
      const std::string here = find(ws_.prefix());
      if (!here.empty() && ws_.own_prefix() && works == Layout::Moved && !tried) {
        tried = true;
        ws_.arrange(Layout::OldPrefix);
        ConsumerLab::Whole there = whole;
        for (auto& w : there) w = replace_all(w, (ws_.root() / "moved").generic_string(), ws_.original_prefix().generic_string());
        still = needed_libraries(lab_.build(this->here(pkg, rel), {target}, hint, {there}).front().run.output);
        ws_.arrange(works);
      }
      if (tried && !here.empty() && std::none_of(still.begin(), still.end(), [&](const auto& s) { return s.name == n.name; }))
        report_.add({opt_.allow_fixed_prefix ? Level::Note : Level::Error, "fixed-prefix", subject,
                     "finds " + n.name + " only while the prefix stays at the path given when the library was configured. An INSTALL_RPATH "
                     "with $ORIGIN would not need it.", {ws_.pretty(n.line)}});
      else if (!here.empty())
        report_.add({Level::Error, "library-not-found", subject,
                     "needs " + n.name + ", which is installed as <prefix>/" + here + ", and nothing tells the linker to look there. An "
                     "INSTALL_RPATH with $ORIGIN would.", {ws_.pretty(n.line)}});
      else if (!ws_.own_prefix())
        report_.add({Level::Unchecked, "library-not-found", subject, "needs " + n.name + ", which is not in this prefix, and the linker does not find it.", {ws_.pretty(n.line)}});
      else if (!find(ws_.build_now()).empty() || !find(ws_.source_now()).empty())
        report_.add({Level::Error, "library-not-found", subject, "needs " + n.name + ", which the library's build made but which was not installed.", {ws_.pretty(n.line)}});
    }
  }

  // The linker does not look at programs and at plugins, which nobody links to. So
  // this looks for what they need in the places where the system's loader looks.
  void loaded_libraries() {
    if (!kSharedToo || !ws_.own_prefix() || !opt_.packages.empty() || interrupted()) return;
    struct Loaded {
      fs::path path;
      ElfFile elf;
      std::vector<fs::path> search;
    };
    std::vector<Loaded> all;
    std::map<std::string, fs::path> installed;  // by name
    bool other_way = false;  // a script or a file for ldconfig can name more folders
    std::error_code ec;
    for (const auto& p : list_files(ws_.prefix())) {
      installed.emplace(p.filename().string(), p);
      if (fs::is_symlink(p, ec)) continue;
      if (auto elf = read_elf(p)) {
        Loaded l{p, std::move(*elf), {}};
        for (const auto& s : l.elf.search) {
          const std::string folder = replace_all(replace_all(s, "${ORIGIN}", "$ORIGIN"), "$ORIGIN", p.parent_path().string());
          other_way = other_way || contains(folder, "$");  // $LIB, which depends on the system
          l.search.push_back(fs::path(folder).lexically_normal());
        }
        all.push_back(std::move(l));
      } else if (fs::file_size(p, ec) < 1000000) {
        other_way = other_way || contains(p.generic_string(), "ld.so.conf") || contains(read_file(p), "LD_LIBRARY_PATH");
      }
    }
    std::vector<fs::path> usual;
    for (const char* folder : {"/lib", "/usr/lib", "/usr/local/lib"}) {
      usual.insert(usual.end(), {folder, folder + std::string("64"), folder + std::string("32")});
      for (const auto& e : fs::directory_iterator(folder, ec))
        if (contains(e.path().filename().string(), "-linux-")) usual.push_back(e.path());
    }
    const std::string libdir = cache_value(ws_.build_now(), "CMAKE_INSTALL_LIBDIR");
    auto usual_in_prefix = [&](const fs::path& file) {
      const std::string folder = file.lexically_relative(ws_.prefix()).parent_path().generic_string();
      return folder == "lib" || folder == "lib64" || folder == "lib32" || folder == libdir || (folder.starts_with("lib/") && contains(folder, "-linux-") && folder.find('/', 4) == folder.npos);
    };
    for (const auto& l : all) {
      const std::string subject = relative(ws_, l.path);
      if (std::any_of(report_.findings.begin(), report_.findings.end(), [&](const auto& f) { return f.subject == subject && (f.kind == "library-not-found" || f.kind == "fixed-prefix"); }))
        continue;  // the linker has said it
      for (const auto& name : l.elf.needed) {
        auto has = [&](const fs::path& folder) { return is_file(folder / name); };
        if (contains(name, "/") || std::any_of(l.search.begin(), l.search.end(), has) || std::any_of(usual.begin(), usual.end(), has)) continue;
        const auto it = installed.find(name);
        if (it != installed.end()) {
          const fs::path file = it->second, folder = file.parent_path();
          if (other_way || usual_in_prefix(file)) continue;
          // What the program or another library has loaded before is not looked for again.
          if (!l.elf.program && std::any_of(all.begin(), all.end(), [&](const auto& o) {
                return std::find(o.search.begin(), o.search.end(), folder) != o.search.end() &&
                       (o.elf.old_rpath || std::find(o.elf.needed.begin(), o.elf.needed.end(), name) != o.elf.needed.end());
              }))
            continue;
          const std::string old = (ws_.original_prefix() / folder.lexically_relative(ws_.prefix())).lexically_normal().generic_string();
          if (std::any_of(l.search.begin(), l.search.end(), [&](const auto& s) { return s.generic_string() == old; }))
            report_.add({opt_.allow_fixed_prefix ? Level::Note : Level::Error, "fixed-prefix", subject,
                         "finds " + name + " only while the prefix stays at the path given when the library was configured. An INSTALL_RPATH "
                         "with $ORIGIN would not need it.", {}});
          else
            report_.add({Level::Error, "library-not-found", subject,
                         "needs " + name + ", which is installed as " + relative(ws_, file) + ", and nothing tells the system to look there when it starts or loads this file. An "
                         "INSTALL_RPATH with $ORIGIN would.", {}});
        } else if (made_by_author(name)) {
          report_.add({Level::Error, "library-not-found", subject, "needs " + name + ", which the library's build made but which was not installed.", {}});
        }
      }
    }
  }

  // Nobody knows how to call the functions and macros of a package. But a file or
  // target that a function names and that is not there can be seen without.
  void functions() {
    if (!ws_.own_prefix() || interrupted()) return;
    const std::string list_dir = "${CMAKE_CURRENT_LIST_DIR}", function_dir = "${CMAKE_CURRENT_FUNCTION_LIST_DIR}";
    struct Function {
      std::string name;
      fs::path file;
      std::vector<CMakeCommand> body;
    };
    std::vector<Function> all;
    std::set<std::string> called;             // by the package itself while it loads
    std::vector<std::string> outside;         // every argument that is not in a function
    std::map<fs::path, std::set<std::string>> folders;  // variables with the folder of their file
    for (const auto& p : list_files(ws_.prefix())) {
      if (p.extension() != ".cmake") continue;
      int depth = 0;
      for (auto& c : parse_cmake(read_file(p))) {
        if (c.name == "function" || c.name == "macro") {
          if (depth++ == 0) all.push_back({c.args.empty() ? "" : c.args[0], p, {}});
        } else if (c.name == "endfunction" || c.name == "endmacro") {
          --depth;
        } else if (depth > 0) {
          all.back().body.push_back(std::move(c));
        } else {
          called.insert(c.name);
          if (c.name == "set" && c.args.size() >= 2 && (c.args[1] == list_dir || c.args[1] == list_dir + "/")) folders[p].insert("${" + c.args[0] + "}");
          outside.insert(outside.end(), c.args.begin(), c.args.end());
        }
      }
    }
    const std::string text_outside = join(outside, " ");
    std::set<std::string> written;  // by another function, which can come first
    for (const auto& f : all)
      for (const auto& c : f.body)
        if ((c.name == "file" || c.name == "configure_file") && c.args.size() > 1 && c.args[0] != "READ" && c.args[0] != "STRINGS") written.insert(c.args.begin() + 1, c.args.end());
    for (const auto& f : all) {
      std::string guards;  // what the function asks for before it uses it
      for (const auto& c : f.body)
        if (c.name == "if" || c.name == "elseif") guards += join(c.args, " ") + " ";
      const bool loads_more = std::any_of(f.body.begin(), f.body.end(), [](const auto& c) { return c.name == "find_package" || c.name == "find_dependency" || c.name == "include"; });
      const bool sets_list_dir = std::any_of(f.body.begin(), f.body.end(), [](const auto& c) { return c.name == "set" && !c.args.empty() && c.args[0] == "CMAKE_CURRENT_LIST_DIR"; });
      std::set<std::string> said;
      auto report = [&](const std::string& what, const std::string& message) {
        if (said.insert(what).second) report_.add({Level::Error, "function-broken", "function " + f.name, message, {relative(ws_, f.file)}});
      };
      int conditions = 0;  // around the command. They can say that something is there.
      for (const auto& c : f.body) {
        conditions += (c.name == "if") - (c.name == "endif");
        if (c.name == "if" || c.name == "elseif" || c.name == "message") continue;
        const bool reads = reads_files(c);
        bool output = false;  // the names after OUTPUT
        for (const auto& a : c.args) {
          if (!a.empty() && a.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_") == a.npos) output = a == "OUTPUT" || a == "BYPRODUCTS";
          if (const size_t end = a.find("}/"); reads && !output && a.starts_with("${") && end != a.npos && a.find_first_of("$<*;", end) == a.npos && !contains(guards, a)) {
            const std::string folder = a.substr(0, end + 1), rest = a.substr(end + 2);
            const fs::path file = (f.file.parent_path() / rest).lexically_normal();
            std::error_code ec;
            const bool there = fs::exists(file, ec);
            if (rest.empty()) continue;
            if (folder == list_dir && there && !sets_list_dir && !called.count(lower(f.name)))
              report(a, "uses " + a + ". In a function that is the folder of the file that calls it, and " + relative(ws_, file) + " is not found. CMAKE_CURRENT_FUNCTION_LIST_DIR is the folder of the function.");
            if ((folder == function_dir || folders[f.file].count(folder)) && !there && conditions == 0 && !written.count(a) && made_by_author(file.filename().string()) && is_inside(file, ws_.prefix()))
              report(a, "uses " + relative(ws_, file) + ", which the library has but which was not installed.");
          }
          // Only names in the own namespace, and only if nothing makes them from parts.
          const size_t colons = a.find("::");
          if (c.name != "target_link_libraries" && c.name != "add_dependencies" && c.name != "add_custom_command" && c.name != "add_custom_target") continue;
          if (colons == a.npos || colons == 0 || a.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.+:") != a.npos) continue;
          const std::string space = a.substr(0, colons + 2);
          const bool own = std::any_of(seen_.begin(), seen_.end(), [&](const auto& t) { return t.name.starts_with(space); });
          if (own && conditions == 0 && !loads_more && !has_word(text_outside, a) && !has_word(guards, a) && !contains(text_outside, space + "$") && !made_in(all, a))
            report(a, "uses the target " + a + ", which the package does not have.");
        }
      }
    }
  }

  // Whether the paths in this command are of files that have to be there.
  static bool reads_files(const CMakeCommand& c) {
    if (std::find(c.args.begin(), c.args.end(), "OPTIONAL") != c.args.end()) return false;
    if (c.name == "file") return !c.args.empty() && (c.args[0] == "READ" || c.args[0] == "STRINGS" || c.args[0] == "COPY");
    return c.name == "configure_file" || c.name == "include" || c.name == "target_sources" || c.name == "add_library" || c.name == "add_executable" ||
           c.name == "execute_process" || c.name == "add_custom_command" || c.name == "add_custom_target";
  }

  // Some functions make the target that others use.
  template <class Functions>
  static bool made_in(const Functions& all, const std::string& target) {
    return std::any_of(all.begin(), all.end(), [&](const auto& f) {
      return std::any_of(f.body.begin(), f.body.end(), [&](const auto& c) { return (c.name == "add_library" || c.name == "add_executable") && !c.args.empty() && c.args[0] == target; });
    });
  }

  bool made_by_author(const std::string& name) const {
    for (const auto& root : {ws_.build_now(), ws_.source_now()})
      for (const auto& p : list_files(root))
        if (p.filename() == name) return true;
    return false;
  }

  // Without the symbols that a shared library lacks, unless it is this one. A
  // library that needs another one the linker did not find does not count too.
  static std::string without_other_libraries(const std::string& output, const std::vector<std::string>& own) {
    const auto needed = needed_libraries(output);
    std::string out;
    for (const auto& l : split_lines(output)) {  // "/usr/bin/ld: <folder>/libtoy.so: undefined reference to `foo()'"
      const size_t end = l.find(": undefined reference to "), start = l.find("ld: ");
      if (end != l.npos && start < end) {
        const fs::path file = l.substr(start + 4, end - start - 4);
        std::error_code ec;
        if ((file.extension() == ".so" || contains(file.filename().string(), ".so.")) &&
            (std::none_of(own.begin(), own.end(), [&](const auto& f) { return fs::equivalent(file, f, ec); }) ||
             std::any_of(needed.begin(), needed.end(), [&](const auto& n) { return n.by == file; })))
          continue;
      }
      out += l + "\n";
    }
    return out;
  }

  std::vector<std::string> linker_lines(const RunResult& r) const {
    for (const auto& l : split_lines(r.output))
      if (contains(l, "ld: ") || contains(l, "lld: ") || contains(l, "error LNK")) return {ws_.pretty(l)};
    return error_lines(ws_, r, 3);
  }

  void depends_on_place(const std::string& subject, Layout works, const RunResult& failed) {
    if (works == Layout::OldPrefix)
      report_.add({opt_.allow_fixed_prefix ? Level::Note : Level::Error, "fixed-prefix", subject,
                   "works only while the prefix stays at the path given when the library was configured.",
                   error_lines(ws_, failed)});
    else
      report_.add({Level::Error, "needs-author-tree", subject,
                   "works only while the library's source and build folders exist.", error_lines(ws_, failed)});
  }

  // Where the source has a header that an installed file did not get.
  std::string in_source(const MissingFile& m) const {
    if (m.name.empty() || !ws_.own_prefix() || !is_inside(m.from, ws_.prefix())) return {};
    for (const auto& p : list_files(ws_.prefix()))
      if (same_or_below(p.generic_string(), without_dots(m.name))) return {};
    for (const auto& p : list_files(ws_.source_now()))
      if (const fs::path rel = p.lexically_relative(ws_.source_now()); same_or_below(rel.generic_string(), without_dots(m.name)) && (!third_party(rel) || same_project(ws_, rel, m.from)))
        return rel.generic_string();
    return {};
  }

  // True if what is missing for this target is missing for one that it links to,
  // and that one has been reported.
  bool explained(const std::string& name, const std::set<std::string>& linked, const std::set<std::string>& missing) {
    std::set<std::string> left = missing;
    Mistake* first = nullptr;
    for (auto& [other, m] : mistakes_) {
      if (!linked.count(other)) continue;
      if (std::erase_if(left, [&](const auto& x) { return m.missing.count(x) > 0; }) && !first) first = &m;
    }
    if (!first || !left.empty()) {
      mistakes_[name] = {missing, {}, report_.findings.size()};
      return false;
    }
    first->followers.push_back(name);
    return true;
  }

  // Builds a consumer that looks for everything the package looks for under some
  // condition, and returns the missing targets that turn up then. If the
  // condition can be a component, they are taken out of missing.
  std::vector<std::string> found_by_lookups(const PackageConfig& pkg, const ProbedTarget& t, bool hint, Layout layout,
                                            std::vector<std::string>& missing, RunResult& failed) {
    const LookupBuild with = lab_.build_with_lookups(pkg, t.name, hint, missing);
    const auto still = targets_not_found(with.build.run.output);
    if (!with.tried || (!with.build.run.ok() && still.empty())) return {};  // or another error
    const bool components = folder_reads_components(pkg);
    auto not_here = [&](const std::string& target) {
      return components && std::any_of(with.absent.begin(), with.absent.end(), [&](const auto& a) { return lower(a) == name_space(target); });
    };
    std::vector<std::string> found;
    for (const auto& m : missing)
      if (not_here(m) || std::find(still.begin(), still.end(), m) == still.end()) found.push_back(m);
    if (!components || found.empty()) return found;
    on_request_[join(found, ", ")].push_back(t.name);
    missing = still;
    std::erase_if(missing, not_here);
    if (!missing.empty()) failed = with.build.run;
    if (with.build.run.ok() && !with.build.compile_command.empty()) {
      auto command = compile_flags(with.build.compile_command);
      for (auto& a : command) a = after_move(a, layout);
      add_command(t, command);
    }
    return {};
  }

  void add_command(const ProbedTarget& t, const std::vector<std::string>& command) {
    if (std::find(commands_.begin(), commands_.end(), command) == commands_.end()) commands_.push_back(command);
    with_command_.insert(t.name);
    for (const auto* list : {&t.files, &t.named_files})
      for (const auto& f : *list) files_.insert(library_name(f));
  }

  // Headers can belong to a target that was not tried, for example because it is
  // for a component. What the package would give to its consumers is in the
  // exported file. The headers are also tried with that, so that nobody is blamed
  // for it. Returns false if there is no such target.
  bool add_other_targets() {
    std::vector<ExportedTarget> others = exported_targets(ws_.prefix());
    std::erase_if(others, [&](const auto& t) {
      if (with_command_.count(t.name)) return true;
      return !ws_.own_prefix() && std::none_of(tried_.begin(), tried_.end(), [&](const auto& x) {
        return (ws_.prefix() / std::get<1>(x)).parent_path() == t.file.parent_path();
      });
    });
    if (others.empty()) return false;
    std::erase_if(others, [&](const auto& t) { return not_included_.count(t.name) > 0; });
    const auto base = *std::max_element(commands_.begin(), commands_.end(), [](const auto& a, const auto& b) {
      return include_dirs(a).size() < include_dirs(b).size();
    });
    const bool msvc = msvc_style(base);
    CompileCommands more;
    for (const auto& t : others) {
      std::vector<std::string> flags;
      for (const auto& d : t.include_dirs)
        if (is_folder(d)) flags.push_back((msvc ? "/I" : "-I") + fs::path(d).lexically_normal().generic_string());
      for (const auto& d : t.definitions) flags.push_back((msvc ? "/D" : "-D") + d);
      for (const auto& f : t.features)
        if (const int year = f.starts_with("cxx_std_") ? std::atoi(f.c_str() + 8) : 0; msvc && year >= 17)
          flags.push_back("/std:c++" + (year > 20 ? "latest" : std::to_string(year)));
        else if (!msvc && year > 17)  // the default of the compilers is 17
          flags.push_back("-std=c++" + std::to_string(year));
      // Two components can give the same macro two values.
      auto command = std::find_if(more.begin(), more.end(), [&](const auto& c) {
        return std::none_of(t.definitions.begin(), t.definitions.end(), [&](const std::string& d) {
          const std::string name = d.substr(0, d.find('='));
          return std::any_of(c.begin(), c.end(), [&](const auto& a) { return a.size() > 2 && a[1] == 'D' && a.substr(2, a.find('=') - 2) == name && a.substr(2) != d; });
        });
      });
      if (command == more.end()) command = more.insert(more.end(), base);
      for (const auto& f : flags)
        if (std::find(command->begin(), command->end(), f) == command->end()) command->push_back(f);
    }
    for (const auto& c : more)
      if (std::find(commands_.begin(), commands_.end(), c) == commands_.end()) commands_.push_back(c);
    return true;
  }

  void target_failed(const PackageConfig& moved, const fs::path& rel, const ProbedTarget& t, const std::set<std::string>& linked,
                     const TargetBuild& first, bool hint, Layout from) {
    if (ws_.own_prefix()) {
      for (Layout l : {Layout::OldPrefix, Layout::AuthorTree}) {
        if (l <= from) continue;
        ws_.arrange(l);
        auto again = lab_.build(here(moved, rel), {t.name}, hint).front();
        if (!again.run.ok()) continue;
        later_.insert(t.name);
        depends_on_place("target " + t.name, l, first.run);
        accept(moved.name, t, again, l);
        return;
      }
      ws_.arrange(from);
    }
    RunResult failed = first.run;
    auto missing = targets_not_found(failed.output);
    std::vector<std::string> conditional;  // the package looks for these, but not now
    if (!missing.empty()) {
      conditional = found_by_lookups(here(moved, rel), t, hint, from, missing, failed);
      if (missing.empty()) return;
    }
    if (!missing.empty())
      if (const PackageConfig loader = package_with_component(here(moved, rel)); from == Layout::Moved && !loader.name.empty())
        if (const auto by = lab_.build(loader, {t.name}, false).front(); by.run.ok()) {
          report_.add({Level::Note, "forgotten-dependency", "target " + t.name,
                       "links to " + join(missing, ", ") + ", and find_package(" + moved.name + ") never finds it. It works by way of " + way(loader) + ".",
                       error_lines(ws_, about(failed, missing.front()))});
          accept(loader.name, t, by, from);
          whole_library(loader, {t}, false, from);
          later_.insert(t.name);
          return;
        }
    report_.unusable.push_back(t.name + " (package " + moved.name + ")");
    broken_ = true;
    const std::string subject = "target " + t.name;
    if (!missing.empty()) {
      if (explained(t.name, linked, {missing.begin(), missing.end()})) return;
      std::vector<std::string> between = targets_between(failed.output, missing.front());
      std::erase_if(between, [&](const std::string& n) { return n == t.name || std::find(names_.begin(), names_.end(), n) != names_.end(); });
      // CMake 3.20 does not say who needs it.
      const bool expression = contains(failed.output, "Error evaluating generator expression");
      const bool direct = expression || std::any_of(seen_.begin(), seen_.end(), [&](const auto& x) {
        return (x.name == t.name || linked.count(x.name)) && contains(join(x.links, ";"), missing.front());
      });
      const std::string where = where_defined(missing.front(), ws_.prefix() / rel);
      report_.add({Level::Error, "forgotten-dependency", subject,
                   (expression ? "needs " : "links to ") + join(missing, ", ") +
                       (!between.empty() ? " by way of " + between.front() : direct ? "" : " by way of a dependency") + ", and the package config " +
                       (conditional.empty() ? "never finds it. " + (where.empty() ? advice(missing.front()) : where)
                                            : std::string("looks for that only under a condition that is not met here.")),
                   error_lines(ws_, about(failed, missing.front()))});
    } else if (const MissingFile m = missing_file(first.run.output); !in_source(m).empty()) {
      // Linking to a target with C++20 modules compiles its module files.
      report_.add({Level::Error, "missing-header", relative(ws_, m.from),
                   relative(ws_, m.from) + ":" + std::to_string(m.number) + " asks for \"" + m.name + "\". It exists as <source>/" +
                       in_source(m) + " but was not installed.", error_lines(ws_, first.run)});
    } else if (auto folders = missing_folders(first.run.output); !folders.empty()) {
      if (explained(t.name, linked, folders)) return;
      report_.add({Level::Error, "wrong-include-dir", subject, "names an include folder that was not installed.",
                   error_lines(ws_, first.run)});
    } else if (auto libraries = missing_libraries(first.run.output); !libraries.empty()) {
      // find_library(EXT ...) leaves EXT-NOTFOUND, and the package does not ask for that.
      const std::string end = "-NOTFOUND";
      if (std::all_of(libraries.begin(), libraries.end(), [&](std::string l) {
            if (l.starts_with("-l")) l.erase(0, 2);
            if (l.ends_with(".lib")) l.resize(l.size() - 4);  // in the message of Visual Studio's linker
            if (!l.ends_with(end)) return false;
            const auto sought = sought_by(ws_.prefix() / rel, l.substr(0, l.size() - end.size()));
            return !sought.empty() && own_file_sought(sought, moved.name).empty();
          })) {
        report_.add({Level::Unchecked, "dependency-not-here", subject, "links to a library that find_library() in the package does not find on this machine. Install it, or pass its location after --.",
                     error_lines(ws_, first.run)});
        return;
      }
      if (explained(t.name, linked, {libraries.begin(), libraries.end()})) return;
      report_.add({Level::Error, "library-not-found", subject, "links to a library that is not there, or not where the linker looks for it.",
                   error_lines(ws_, first.run)});
    } else if (auto symbols = undefined_symbols(first.run.output); !symbols.empty()) {  // object files are always linked
      if (explained(t.name, linked, {symbols.begin(), symbols.end()})) return;
      const size_t count = symbols.size();
      if (count > 5) symbols.resize(5);
      report_.add({Level::Error, "undefined-symbols", subject,
                   "does not link even to an empty program, because of " + std::to_string(count) + (count == 1 ? " symbol" : " symbols") + " that neither it nor the libraries it links to define.",
                   symbols});
    } else {
      report_.add({Level::Error, "target-broken", subject, "an empty program that links to it does not build.",
                   error_lines(ws_, first.run)});
    }
  }

  void accept(const std::string& package, const ProbedTarget& t, const TargetBuild& b, Layout layout) {
    report_.usable.push_back(t.name + " (package " + package + ")");
    if (layout <= Layout::OldPrefix) accepted_.insert(t.name);
    std::vector<std::string> machine;
    for (const auto* list : {&t.links, &t.include_dirs})
      for (const auto& x : *list)
        if (fs::path(x).is_absolute() && !ws_.in_prefix(x) && !is_inside(x, ws_.root())) machine.push_back(x);
    if (!machine.empty())
      report_.add({Level::Note, "machine-path", "target " + t.name,
                   "names a full path outside the package. It works only where the dependency is at the same place.",
                   machine});
    if (b.compile_command.empty()) {
      report_.add({Level::Unchecked, "headers", "installed headers",
                   "this CMake generator does not say how it compiles. Use Ninja or Makefiles.", {}});
      return;
    }
    auto command = compile_flags(b.compile_command);
    for (const auto& d : include_dirs(command))  // one way to write the prefix, if a link leads there
      if (!is_inside(d, ws_.prefix()) && ws_.in_prefix(d))
        for (auto& a : command) a = replace_all(a, d.generic_string(), real_path(d).generic_string());
    const std::string old = ws_.original_prefix().generic_string();
    // A config file can add folders by itself. CMake does not check those.
    if (layout == Layout::Moved && ws_.own_prefix() &&
        std::any_of(command.begin(), command.end(), [&](const auto& a) { return mentions_path(a, old); })) {
      std::vector<std::string> flags;
      for (const auto& a : command)
        if (mentions_path(a, old)) flags.push_back(replace_all(a, old, "<old prefix>"));
      report_.add({opt_.allow_fixed_prefix ? Level::Note : Level::Error, "fixed-prefix", "target " + t.name,
                   "builds after the move, but consumers still get paths of the old prefix.", flags});
      layout = Layout::OldPrefix;
    }
    for (auto& a : command) a = after_move(a, layout);
    add_command(t, command);
  }

  // The header checks run with the prefix moved.
  std::string after_move(const std::string& s, Layout now) const {
    if (now == Layout::Moved || !ws_.own_prefix()) return s;
    return replace_all(s, ws_.original_prefix().generic_string(), (ws_.root() / "moved").generic_string());
  }

  // Old packages set Foo_INCLUDE_DIR and give their targets no include folder.
  // Consumers have to add it, so the headers are checked with it.
  bool use_variables() {
    bool any = false;
    for (const auto& [name, dir] : variables_) {
      if (!is_inside(dir, ws_.prefix()) || !is_folder(dir)) continue;
      const auto files = list_files(dir);
      if (std::none_of(files.begin(), files.end(), header_like)) continue;
      for (auto& c : commands_) c.push_back((msvc_style(c) ? "/I" : "-I") + fs::path(dir).lexically_normal().generic_string());
      if (!any && !broken_)
        report_.add({Level::Note, "headers-unreachable", name,
                     "is the only way to the headers. No target gives consumers that folder, so linking to the "
                     "library is not enough.", {}});
      any = true;
    }
    return any;
  }

  static bool has_headers(const fs::path& dir) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
      if (it.depth() > 8)
        it.pop(ec);
      else if (std::error_code no; it->is_regular_file(no) && header_like(it->path()))
        return true;
    return false;
  }

  // The headers of a macOS framework are found by its name, and not in a folder
  // that stands for the first part of <toy/toy.h>.
  std::string framework_with_headers() const {
    for (const auto& c : commands_)
      for (size_t i = 0; i < c.size(); ++i) {
        fs::path dir;
        if (c[i] == "-iframework" && i + 1 < c.size()) dir = c[i + 1];
        else if (c[i].starts_with("-F") && c[i].size() > 2) dir = c[i].substr(2);
        std::error_code ec;
        if (dir.empty() || !ws_.in_prefix(dir)) continue;
        for (const auto& e : fs::directory_iterator(dir, ec))
          if (e.path().extension() == ".framework" && has_headers(e.path() / "Headers")) return relative(ws_, e.path());
      }
    return {};
  }

  std::string module_in_prefix(const std::string& package) const {
    for (const auto& p : list_files(ws_.prefix()))
      if (p.filename() == "Find" + package + ".cmake") return relative(ws_, p);
    return {};
  }

  std::string find_module_in_source(const std::string& package) const {
    if (!ws_.own_prefix() || !module_in_prefix(package).empty()) return {};
    const std::string file = "Find" + package + ".cmake";
    for (const auto& p : list_files(ws_.source_now()))
      if (p.filename() == file) {
        fs::path rel = p.lexically_relative(ws_.source_now());
        if (!third_party(rel)) return rel.generic_string();
      }
    return {};
  }

  // True if a CMake file that its author wrote may define targets that were not
  // seen, for a component or with a name that only CMake can tell.
  bool unknown_targets() const {
    for (const auto& p : list_files(ws_.prefix())) {
      if (p.extension() != ".cmake") continue;
      const std::string text = read_file(p);
      if (text.starts_with("# Generated by CMake")) continue;
      for (const auto& c : parse_cmake(text))
        if (c.name == "add_library" && !c.args.empty() && !with_command_.count(c.args[0])) return true;
    }
    return false;
  }

  void leftovers() {
    if (broken_ || !opt_.packages.empty()) return;
    std::vector<std::string> missed;
    const auto configs = package_configs(ws_.prefix());
    const bool on_request = std::any_of(configs.begin(), configs.end(), [](const auto& c) {
      return reads_components(without_component_macro(read_file(c.file)));
    });
    auto targets = exported_targets(ws_.prefix());
    const size_t libraries = targets.size();
    for (auto& t : exported_targets(ws_.prefix(), "add_executable")) targets.push_back(std::move(t));
    for (size_t i = 0; i < targets.size(); ++i) {
      const auto& t = targets[i];
      if (handled_.count(t.name)) continue;
      const std::string file = t.file.filename().generic_string();
      if (on_request || std::any_of(configs.begin(), configs.end(), [&](const auto& c) { return c.file == t.file || can_include(c, file); })) {
        if (i < libraries) missed.push_back(t.name);
      }
      else {
        not_included_.insert(t.name);
        report_.add({Level::Note, "targets-not-included", t.name,
                     "is defined in " + relative(ws_, t.file) + ", but no config file includes that file. find_package does not give it to anybody.", {}});
      }
    }
    if (!missed.empty())
      report_.add({Level::Unchecked, "targets-not-loaded", join(missed, ", "),
                   "defined in the installed files, but no find_package call here loaded " +
                       std::string(missed.size() == 1 ? "it" : "them") + ". A component, a variable or a function call may be needed.",
                   {}});
  }

  // Targets for a component, for example, and what they link to outside of the
  // package. Threads and the like give no folder.
  TargetNames target_names() const {
    auto last = [](const std::string& name) {
      const size_t at = name.rfind("::");
      return lower(at == name.npos ? name : name.substr(at + 2));
    };
    TargetNames out;
    std::set<std::string> known{"Threads::Threads"};
    for (const auto& t : seen_) {
      if (!with_command_.count(t.name)) continue;
      out.tried.insert(last(t.name));
      known.insert(t.links.begin(), t.links.end());
    }
    known.insert(names_.begin(), names_.end());
    for (const auto& t : exported_targets(ws_.prefix()))
      if (!with_command_.count(t.name) && !not_included_.count(t.name) &&
          std::any_of(t.links.begin(), t.links.end(), [&](const auto& l) { return contains(l, "::") && !known.count(l); }))
        out.untried.insert(last(t.name));
    return out;
  }

  void headers() {
    if (interrupted()) return;
    if (commands_.empty()) {
      if (broken_)
        report_.add({Level::Unchecked, "headers", "installed headers", "no target was usable, so no header was tried. Run the check again after fixing that.", {}});
      return;
    }
    if (!broken_ && check_no_headers(ws_, report_)) return;
    const std::string framework = framework_with_headers();
    if (!framework.empty())
      report_.add({Level::Unchecked, "headers", framework, "is a framework. The #include lines of its headers are not followed.", {}});
    const CompileCommands tried = commands_;
    const std::set<std::string>* libraries = add_other_targets() ? &files_ : nullptr;
    std::vector<fs::path> installed;
    if (fs::path inc = ws_.prefix() / "include"; fs::exists(inc)) installed = list_files(inc);
    std::set<fs::path> dirs;
    for (const auto& c : commands_)
      for (const auto& d : include_dirs(c))
        if (is_inside(d, ws_.prefix())) dirs.insert(d);
    std::erase_if(installed, [](const fs::path& p) { return !header_like(p); });
    // A folder without headers does not count if there are headers elsewhere.
    bool wrong = !dirs.empty() && std::none_of(dirs.begin(), dirs.end(), has_headers);
    if (wrong && installed.empty())  // lib/toy/include and the like
      for (const auto& p : list_files(ws_.prefix()))
        if (const fs::path rel = p.lexically_relative(ws_.prefix()); main_header(p) && std::any_of(rel.begin(), rel.end(), [](const auto& part) { return part.string().starts_with("include"); }))
          installed.push_back(p);
    wrong = wrong && !installed.empty();
    bool reachable = !dirs.empty() && !wrong;
    if (!reachable && !ws_.own_prefix()) {
      report_.add({Level::Unchecked, "headers", "installed headers",
                   wrong ? "the include folders that the targets give hold no header, so none was tried."
                         : "no target names an include folder of this prefix, so no header was tried.", {}});
      return;
    }
    if (!reachable && !framework.empty()) return;
    if (!reachable) reachable = use_variables();
    if (!reachable) {
      check_includes(ws_, commands_, libraries, target_names(), report_);  // of module files, they need no include folder
      if (installed.empty()) return;
      // The mistake is that path, and it has a finding of its own.
      auto of_author = [&](const auto& d) { return is_inside(d, ws_.source()) || is_inside(d, ws_.build()); };
      if (std::any_of(report_.findings.begin(), report_.findings.end(), [](const auto& f) { return f.level == Level::Error && (f.kind == "leaked-path" || f.kind == "needs-author-tree"); }) &&
          (std::any_of(variables_.begin(), variables_.end(), [&](const auto& v) { return of_author(v.second); }) || std::any_of(commands_.begin(), commands_.end(), [&](const auto& c) {
            const auto folders = include_dirs(c);
            return std::any_of(folders.begin(), folders.end(), of_author);
          }))) {
        report_.add({Level::Unchecked, "headers", "installed headers",
                     "consumers get include folders of your source or build folder and none of the package, so no header was tried. Run the check again after fixing that.", {}});
        return;
      }
      Finding f{broken_ ? Level::Unchecked : Level::Error, "headers-unreachable", relative(ws_, installed.front()),
                "", {}};
      f.message = std::string("is installed, but ") + (wrong ? "the include folders that the targets give consumers hold no header" : "no target gives consumers an include folder") +
                  std::string(broken_ ? ". Other targets failed, so this may be a side effect."
                                      : ". Linking to the library does not make its headers available.");
      for (const auto& [name, dir] : variables_)
        f.evidence.push_back(name + " is " + ws_.pretty(replace_all(dir, ws_.original_prefix().generic_string(), "<old prefix>")));
      report_.add(std::move(f));
      return;
    }
    // Targets with more include folders first, they make more headers work.
    std::stable_sort(commands_.begin(), commands_.end(), [](const auto& a, const auto& b) {
      return include_dirs(a).size() > include_dirs(b).size();
    });
    check_includes(ws_, commands_, libraries, target_names(), report_);
    check_other_targets_headers(ws_, tried, report_);
    const auto needed = check_author_flags(ws_, commands_, c_commands_, report_);
    check_documented_headers(ws_, commands_, report_);
    check_left_behind(ws_, commands_, report_);
    std::erase_if(installed, [&](const fs::path& p) {
      return std::any_of(variables_.begin(), variables_.end(), [&](const auto& v) { return is_folder(v.second) && is_inside(real_path(p), real_path(v.second)); });
    });
    if (!broken_ && !unknown_targets()) check_unreachable_headers(ws_, commands_, installed, report_);
    if (opt_.headers) {
      std::vector<std::vector<std::string>> explained;
      for (const auto& flags : needed)  // not a precompiled header, because "alone" is without one
        if (std::none_of(flags.begin(), flags.end(), [](const auto& f) { return f.starts_with("-include ") || f.starts_with("/FI"); }))
          explained.push_back(flags);
      check_headers_alone(ws_, commands_, c_commands_, explained, ws_.own_prefix() || foreign_.empty() ? std::vector<std::string>() : opt_.packages, report_);
    }
  }

  // What a target lacks, and the targets that fail only because they link to it.
  struct Mistake {
    std::set<std::string> missing;
    std::vector<std::string> followers;
    size_t finding = 0;
  };

  const Options& opt_;
  Workspace& ws_;
  ConsumerLab lab_;
  Report report_;
  CompileCommands commands_, c_commands_;  // of C++ programs and of C programs
  std::vector<std::string> names_;  // targets the installed files define
  std::vector<std::pair<PackageConfig, bool>> loaded_;  // and if they needed a hint
  std::vector<std::tuple<std::string, fs::path, fs::path>> tried_;  // package, its config file, the file CMake took
  std::map<std::string, Mistake> mistakes_;  // by target
  std::vector<ProbedTarget> seen_;  // every target that was tried
  size_t refused_ = 0;  // packages that were asked for without the components
  std::set<std::string> handled_, accepted_;
  std::set<std::string> later_;  // targets that do not build with their package alone or after the move
  std::set<std::string> foreign_;  // targets of packages that --package leaves out
  std::set<std::string> with_command_, not_included_;
  std::set<std::string> files_;  // names of the libraries of targets in commands_
  std::map<std::string, std::vector<std::string>> on_request_;  // missing targets, and those that need them for a component
  std::vector<std::pair<std::string, std::string>> variables_;  // Foo_INCLUDE_DIR and a folder in it
  bool broken_ = false;
};

}  // namespace

std::vector<std::string> targets_not_found(const std::string& output) {
  // "... contains: Foo::bar but the target was not found."
  std::set<std::string> names;
  std::string s = one_line(output);
  constexpr std::string_view tail = " but the target was not found";
  for (size_t at = 0; (at = s.find(tail, at)) != s.npos; at += tail.size()) {
    size_t start = s.rfind(' ', at - 1);
    // Older CMake versions put the name in quotes.
    names.insert(replace_all(s.substr(start + 1, at - start - 1), "\"", ""));
  }
  // 'Target "Foo::bar" not found.' inside of a generator expression.
  constexpr std::string_view gone = "\" not found.";
  for (size_t at = 0; (at = s.find(gone, at)) != s.npos; at += gone.size())
    if (const size_t start = s.rfind('"', at - 1); start != s.npos && start >= 7 && s.substr(start - 7, 7) == "Target ")
      if (const std::string name = s.substr(start + 1, at - start - 1); contains(name, "::")) names.insert(name);
  return {names.begin(), names.end()};
}

std::vector<std::string> undefined_symbols(const std::string& output) {
  std::set<std::string> names;
  for (const auto& l : split_lines(output)) {
    if (size_t at = l.find("undefined reference to `"); at != l.npos) {  // GNU ld
      at += 24;
      names.insert(l.substr(at, l.rfind('\'') - at));
    } else if (at = l.find("undefined symbol: "); at != l.npos) {  // lld
      names.insert(trim(std::string_view(l).substr(at + 18)));
    } else if (at = l.find("unresolved external symbol "); at != l.npos) {  // MSVC
      std::string name = l.substr(at + 27);
      name = name.substr(0, name.find(" referenced in"));
      if (name[0] == '"') name = name.substr(1, name.find('"', 1) - 1);  // the mangled name comes after it
      names.insert(name);
    } else if (at = l.find("\", referenced from:"); at != l.npos) {  // Apple's linker
      const size_t start = l.find('"') + 1;
      std::string name = l.substr(start, at - start);
      if (name[0] == '_' && !contains(name, "(")) name.erase(0, 1);
      names.insert(name);
    }
  }
  return {names.begin(), names.end()};
}

std::vector<std::string> archives_that_need(const std::string& output, const std::string& symbol) {
  std::vector<std::string> out;
  std::string file;  // GNU's linker names it once for several lines
  bool wanted = false;
  auto add = [&](const std::string& f) {
    if (!f.empty() && std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
  };
  for (const auto& l : split_lines(output)) {
    if (const size_t end = l.find(".a("), start = l.find("ld: "); end != l.npos && start < end) file = l.substr(start + 4, end - start - 2);
    if (contains(l, "undefined reference to `" + symbol + "'")) add(file);
    if (contains(l, "undefined symbol: ")) wanted = l.ends_with("undefined symbol: " + symbol);  // lld
    if (const size_t at = l.find(" in archive "); wanted && l.starts_with(">>>") && at != l.npos) add(l.substr(at + 12));
  }
  return out;
}

std::vector<std::string> missing_libraries(const std::string& output) {
  std::set<std::string> names;
  auto quoted = [](const std::string& l, size_t at) { return l.substr(at, l.find('\'', at) - at); };
  for (const auto& l : split_lines(output)) {
    if (size_t at = l.find("cannot find "); at != l.npos && contains(l.substr(0, at), "ld") && !contains(l, "warning")) {  // GNU ld
      const std::string name = l.substr(at + 12);
      names.insert(name.substr(0, name.find(": ")));
    } else if (at = l.find("unable to find library -l"); at != l.npos) {  // lld
      names.insert(l.substr(at + 23));
    } else if (at = l.find("ld: library not found for -l"); at != l.npos) {  // Apple's linker
      names.insert(l.substr(at + 26));
    } else if (at = l.find("ld: library '"); at != l.npos) {
      names.insert("-l" + quoted(l, at + 13));
    } else if (contains(l, "error LNK1181") || contains(l, "error LNK1104")) {  // MSVC
      at = l.find('\'');
      names.insert(at == l.npos ? l : quoted(l, at + 1));
    } else if (at = l.find("No rule to make target "); at != l.npos) {  // GNU make, which writes `x' or 'x'
      names.insert(quoted(l, at + 24));
    } else if (at = l.find("ninja: error: '"); at != l.npos && contains(l, "no known rule to make it")) {
      names.insert(quoted(l, at + 15));
    }
  }
  // The build tools can also miss other files.
  std::erase_if(names, [](const std::string& n) {
    if (n.find_first_of("/\\") == n.npos) return n.empty();
    const std::string e = lower(fs::path(n).extension().string());
    return e != ".a" && e != ".lib" && e != ".so" && e != ".dylib" && e != ".tbd" && !contains(n, ".so.");
  });
  return {names.begin(), names.end()};
}

std::vector<NeededLibrary> needed_libraries(const std::string& output) {
  std::vector<NeededLibrary> out;
  constexpr std::string_view key = ", needed by ";
  for (const auto& l : split_lines(output)) {
    const size_t end = l.find(", not found (try using -rpath"), by = l.find(key), start = l.find("warning: ");
    if (end == l.npos || by == l.npos || start == l.npos || by > end || start > by) continue;
    out.push_back({l.substr(start + 9, by - start - 9), l.substr(by + key.size(), end - by - key.size()), l});
  }
  return out;
}

// Many config files ask if they are still in the build folder. That does no
// harm, unlike a command that uses the path.
static bool only_asks(const std::vector<CMakeCommand>& commands, int line, const std::string& path) {
  bool asks = false;
  for (size_t i = 0; i < commands.size() && commands[i].line <= line; ++i) {
    const auto& c = commands[i];
    if (i + 1 < commands.size() && commands[i + 1].line < line) continue;
    if (std::none_of(c.args.begin(), c.args.end(), [&](const auto& a) { return mentions_path(a, path); })) continue;
    if (c.name != "if" && c.name != "elseif" && c.name != "while" && c.name != "message") return false;
    asks = true;
  }
  return asks;
}

// True if a line of a pkg-config file, or the one that it goes on from after a
// backslash, sets a variable or gives flags to consumers.
static bool pc_uses(const std::vector<std::string>& lines, size_t i) {
  while (i > 0 && trim(lines[i - 1]).ends_with("\\")) --i;
  const size_t end = lines[i].find_first_of(":=");
  if (end == std::string::npos) return false;
  const std::string name = lower(trim(std::string_view(lines[i]).substr(0, end)));
  return lines[i][end] == '=' || name.starts_with("libs") || name.starts_with("cflags");
}

static std::string without_pc_comment(const std::string& line) {
  for (size_t i = 0; i < line.size(); ++i)
    if (line[i] == '#' && (i == 0 || line[i - 1] != '\\')) return line.substr(0, i);
  return line;
}

void check_leaked_paths(const Workspace& ws, const std::function<bool(const fs::path&, int)>& reached, Report& report) {
  if (!ws.own_prefix()) return;
  const std::pair<std::string, std::string> places[] = {{ws.source().generic_string(), "source"},
                                                        {ws.build().generic_string(), "build"}};
  for (const auto& p : list_files(ws.prefix())) {
    const std::string ext = lower(p.extension().generic_string());
    const bool cmake = ext == ".cmake", pc = ext == ".pc";
    const bool header = !ext.empty() && (header_like(p) || module_file(p));
    if (!cmake && !pc && !header) continue;
    const std::string text = read_file(p);
    const auto code = split_lines(cmake ? cmake_code(text) : text);
    const auto commands = cmake ? parse_cmake(text) : std::vector<CMakeCommand>();
    std::vector<IncludeLine> includes;
    if (header) includes = include_lines(text);
    int number = 0;
    for (const auto& line : split_lines(text)) {
      ++number;
      const std::string t = trim(line);
      for (const auto& [path, what] : places) {
        if (!mentions_path(t, path)) continue;
        bool matters = false;
        if (cmake) matters = mentions_path(code[static_cast<size_t>(number) - 1], path);
        const bool asks = matters && only_asks(commands, number, path);
        // CMake writes the private include folders of a module here. If the
        // module needs a header from them, that is a finding of its own.
        const bool of_module = matters && t.starts_with("IMPORTED_CXX_MODULES_INCLUDE_DIRECTORIES ");
        if (asks || of_module) matters = false;
        const bool skipped = matters && !reached(p, number);
        if (skipped) matters = false;
        if (pc) matters = mentions_path(without_pc_comment(t), path) && pc_uses(code, static_cast<size_t>(number) - 1);
        if (header)
          matters = std::any_of(includes.begin(), includes.end(), [&](const auto& i) { return i.line == number && mentions_path(i.name, path); });
        std::string shown = ws.pretty(t);
        if (shown.size() > 200) shown = shown.substr(0, 200) + "...";
        report.add({matters ? Level::Error : Level::Note, "leaked-path",
                    relative(ws, p) + (matters ? ":" + std::to_string(number) : ""),
                    "contains the path of the author's " + what + " folder" +
                        (skipped     ? ", in a part that find_package skipped here."
                         : asks      ? ", in a condition or a message."
                         : of_module ? ". It is a private include folder of a C++20 module."
                                     : "."),
                    {shown}});
        if (!matters) break;
      }
    }
  }
}

// With keep, the installed library stays there for the next check.
static Report check_once(const Options& opt, std::unique_ptr<Workspace>* keep = nullptr) {
  Report r;
  try {
    auto ws = std::make_unique<Workspace>(opt);
    if (opt.prefix.empty()) ws->build_and_install();
    r = Checker(opt, *ws).run();
    if (keep) *keep = std::move(ws);
    if (interrupted()) r.stopped = "interrupted";
  } catch (const CheckStopped& e) {
    r = Report();
    r.stopped = e.what();
  }
  return r;
}

static std::vector<Report> check_installed(const Options& opt, std::unique_ptr<Workspace>& keep) {
  if (!opt.shared_and_static) return {check_once(opt, opt.previous.empty() && !opt.pkg_config ? nullptr : &keep)};
  std::vector<Report> out;
  for (const auto& [name, value] : {std::pair{"static", "OFF"}, {"shared", "ON"}}) {
    Options o = opt;
    o.cmake_args.push_back(std::string("-DBUILD_SHARED_LIBS=") + value);
    if (!opt.quiet) std::cerr << "rsconsumer: " << name << " build\n";
    out.push_back(check_once(o));
    out.back().build = name;
    if (interrupted()) return out;
  }
  if (out[0].stopped.empty() && out[1].stopped.empty() && !out[0].types.empty() && out[0].types == out[1].types)
    out[1].add({Level::Note, "same-build", "BUILD_SHARED_LIBS",
                "made no difference, both builds installed the same kinds of targets.", {}});
  return out;
}

std::vector<Report> check(const Options& opt) {
  std::vector<Report> out;
  std::unique_ptr<Workspace> now;
  if (opt.installed) out = check_installed(opt, now);
  if (interrupted()) return out;
  if (out.size() == 1 && (opt.subproject || opt.pkg_config || !opt.previous.empty())) out[0].build = "installed";
  if (opt.pkg_config) {
    if (!opt.quiet) std::cerr << "rsconsumer: used with pkg-config\n";
    out.push_back(check_pkg_config(opt, now));
    if (interrupted()) return out;
  }
  if (!opt.previous.empty()) {
    if (!opt.quiet) std::cerr << "rsconsumer: compared with the previous version\n";
    out.push_back(check_previous(opt, std::move(now)));
    if (interrupted()) return out;
  }
  if (opt.subproject) {
    if (!opt.quiet) std::cerr << "rsconsumer: as a part of another project\n";
    out.push_back(check_subproject(opt));
  }
  return out;
}
