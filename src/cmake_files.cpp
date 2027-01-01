// SPDX-License-Identifier: GPL-3.0-or-later
#include "cmake_files.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace {

class Reader {
 public:
  explicit Reader(std::string_view text) : s_(text) {}

  std::string code() {
    commands();
    return std::move(code_);
  }

  std::vector<CMakeCommand> commands() {
    std::vector<CMakeCommand> out;
    while (skip_space(), i_ < s_.size()) {
      if (!word_char(s_[i_])) {
        next();
        continue;
      }
      CMakeCommand c;
      c.line = line_;
      while (i_ < s_.size() && word_char(s_[i_])) c.name += next();
      c.name = lower(c.name);
      while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t')) next();
      if (i_ >= s_.size() || s_[i_] != '(') continue;
      next();
      arguments(c.args);
      out.push_back(std::move(c));
    }
    return out;
  }

 private:
  static bool word_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

  char next() {
    if (s_[i_] == '\n') ++line_;
    return s_[i_++];
  }

  // Length of a "[==[" opener at the current position, or 0.
  size_t bracket_open() const {
    if (i_ >= s_.size() || s_[i_] != '[') return 0;
    size_t j = i_ + 1;
    while (j < s_.size() && s_[j] == '=') ++j;
    return j < s_.size() && s_[j] == '[' ? j - i_ + 1 : 0;
  }

  std::string bracket(size_t open) {
    std::string close = "]" + std::string(open - 2, '=') + "]";
    size_t start = i_ + open, end = s_.find(close, start);
    if (end == s_.npos) end = s_.size();
    std::string body(s_.substr(start, end - start));
    size_t stop = std::min(s_.size(), end + close.size());
    while (i_ < stop) next();
    return body;
  }

  void skip_space() {
    while (i_ < s_.size()) {
      if (std::isspace(static_cast<unsigned char>(s_[i_]))) {
        next();
      } else if (s_[i_] == '#') {
        const size_t start = i_;
        next();
        if (size_t n = bracket_open())
          bracket(n);
        else
          while (i_ < s_.size() && s_[i_] != '\n') next();
        for (size_t k = start; k < i_; ++k)
          if (code_[k] != '\n') code_[k] = ' ';
      } else {
        break;
      }
    }
  }

  void arguments(std::vector<std::string>& args) {
    int depth = 1;
    while (skip_space(), i_ < s_.size()) {
      char c = s_[i_];
      if (c == '(') {
        ++depth;
        next();
      } else if (c == ')') {
        next();
        if (--depth == 0) return;
      } else if (c == '"') {
        next();
        std::string a;
        while (i_ < s_.size() && s_[i_] != '"') {
          if (s_[i_] == '\\' && i_ + 1 < s_.size()) next();
          a += next();
        }
        if (i_ < s_.size()) next();
        args.push_back(std::move(a));
      } else if (size_t n = bracket_open()) {
        args.push_back(bracket(n));
      } else {
        std::string a;
        while (i_ < s_.size() && !std::isspace(static_cast<unsigned char>(s_[i_])) &&
               !contains("()#\"", s_.substr(i_, 1))) {
          if (s_[i_] == '\\' && i_ + 1 < s_.size()) next();
          a += next();
        }
        args.push_back(std::move(a));
      }
    }
  }

  std::string_view s_;
  std::string code_{s_};
  size_t i_ = 0;
  int line_ = 1;
};

bool find_module(const fs::path& p) { return p.filename().generic_string().starts_with("Find"); }

// set_target_properties(toy::toy PROPERTIES INTERFACE_COMPILE_DEFINITIONS "A=1;B" ...)
// in a file made by install(EXPORT). prefix is what CMake calls _IMPORT_PREFIX.
void read_usage(const CMakeCommand& c, const fs::path& prefix, std::vector<ExportedTarget>& targets) {
  if (c.args.size() < 4 || c.args[1] != "PROPERTIES") return;
  const auto t = std::find_if(targets.begin(), targets.end(), [&](const auto& x) { return x.name == c.args[0]; });
  if (t == targets.end()) return;
  for (size_t i = 2; i + 1 < c.args.size(); i += 2) {
    if (c.args[i] == "INTERFACE_LINK_LIBRARIES") {
      std::istringstream list(c.args[i + 1]);
      constexpr std::string_view only = "$<LINK_ONLY:";
      for (std::string x; std::getline(list, x, ';');)
        if (x.starts_with(only) && x.ends_with(">"))
          t->linker_only.push_back(x.substr(only.size(), x.size() - only.size() - 1));
        else if (!x.empty())
          t->links.push_back(x);
    }
    std::vector<std::string>* to = c.args[i] == "INTERFACE_INCLUDE_DIRECTORIES"  ? &t->include_dirs
                                   : c.args[i] == "INTERFACE_COMPILE_DEFINITIONS" ? &t->definitions
                                   : c.args[i] == "INTERFACE_COMPILE_FEATURES"    ? &t->features
                                                                                  : nullptr;
    if (!to) continue;
    std::istringstream list(replace_all(c.args[i + 1], "${_IMPORT_PREFIX}", prefix.generic_string()));
    for (std::string x; std::getline(list, x, ';');) {
      // $<$<COMPILE_LANGUAGE:CXX>:A=1> can be true, so take A=1.
      if (to == &t->definitions && x.starts_with("$<") && x.ends_with(">"))
        if (x = x.substr(x.rfind(':') + 1); !x.empty()) x.pop_back();
      if (!x.empty() && !contains(x, "$")) to->push_back(x);
    }
  }
}

// True if an install script sends the rules after it to another folder. expand
// fills in the variables that are known.
template <class Expand>
bool moves_install(const CMakeCommand& c, const fs::path& prefix, const Expand& expand) {
  const auto& a = c.args;
  if (a.empty() || c.name == "if" || c.name == "elseif" || c.name == "while" || c.name == "message" || c.name == "cmake_print_variables") return false;
  auto same = [&](const std::string& s) { return expand(s + "/") == prefix.generic_string() + "/"; };
  if (a[0] == "ENV{DESTDIR}") return c.name == "set" && a.size() > 1 && !expand(a[1]).empty();
  const auto at = std::find(a.begin(), a.end(), "CMAKE_INSTALL_PREFIX");
  if (at == a.end()) return false;
  if (c.name == "set") return at == a.begin() && !(a.size() > 1 && same(a[1]));
  if (c.name == "string") {  // CMake writes this one itself
    return !(a.size() == 6 && a[0] == "REGEX" && a[1] == "REPLACE" && a[2] == "/$" && a[3].empty() && a[4] == *at && same(a[5]));
  }
  if (c.name == "file" && a[0] == "TO_CMAKE_PATH") return !(a.size() == 3 && same(a[1]));
  if (c.name == "get_filename_component") return at == a.begin() && !(a.size() == 3 && same(a[1]) && (a[2] == "ABSOLUTE" || a[2] == "REALPATH"));
  if (c.name == "cmake_path") {  // most of them only read it
    if (a[0] == "CONVERT") return a.back() == *at;
    const auto out = std::find(a.begin(), a.end(), "OUTPUT_VARIABLE");
    if (out != a.end()) return out + 1 != a.end() && out[1] == *at;
    return a.back() == *at || (at == a.begin() + 1 && (a[0] == "SET" || a[0] == "ABSOLUTE_PATH" || a[0] == "RELATIVE_PATH" || a[0].starts_with("APPEND") ||
                                                       a[0].starts_with("REMOVE") || a[0].starts_with("REPLACE")));
  }
  return true;
}

}  // namespace

std::vector<CMakeCommand> parse_cmake(std::string_view text) { return Reader(text).commands(); }

std::string cmake_code(std::string_view text) { return Reader(text).code(); }

std::vector<ExportedTarget> exported_targets(const fs::path& prefix, std::string_view command) {
  std::vector<ExportedTarget> out;
  std::set<std::string> seen;
  for (const auto& p : list_files(prefix)) {
    // A bundled FindFoo.cmake describes someone else's library.
    if (p.extension() != ".cmake" || find_module(p)) continue;
    for (const auto& c : parse_cmake(read_file(p))) {
      if (c.name == "set_target_properties") read_usage(c, prefix, out);
      if (c.name != command || c.args.size() < 2) continue;
      if (std::find(c.args.begin(), c.args.end(), "IMPORTED") == c.args.end()) continue;
      if (contains(c.args[0], "${") || !seen.insert(c.args[0]).second) continue;
      out.push_back({c.args[0], p, c.line, {}, {}, {}, {}, {}});
    }
  }
  return out;
}

std::vector<PackageConfig> package_configs(const fs::path& prefix) {
  std::vector<PackageConfig> out;
  for (const auto& p : list_files(prefix)) {
    std::string f = p.filename().generic_string();
    for (std::string_view tail : {"-config.cmake", "Config.cmake"})
      if (f.size() > tail.size() && f.ends_with(tail)) {
        // toyVersionConfig.cmake is a version file with the words in the wrong order.
        if (!lower(f).ends_with("version" + lower(tail)) || !has_word(cmake_code(read_file(p)), "PACKAGE_VERSION_COMPATIBLE"))
          out.push_back({f.substr(0, f.size() - tail.size()), p});
        break;
      }
  }
  return out;
}

namespace {

// One file(INSTALL) of an install script.
struct InstallRule {
  std::string shown, folder;  // the destination as it is written, and the full path
  std::string rename;
  bool folders = false;  // install(DIRECTORY)
  std::vector<fs::path> files;
};

// Rules that write through a symbolic link that leads out of the prefix. It can be
// one that another rule installs. What a PATTERN leaves out is not known here.
std::vector<std::string> through_links(const std::vector<InstallRule>& rules, const fs::path& prefix) {
  std::map<fs::path, fs::path> links;                    // the link in the prefix, and where it leads
  std::vector<std::pair<fs::path, std::string>> places;  // folders that rules write to
  std::error_code ec;
  auto add_link = [&](const fs::path& place, const fs::path& link) {
    std::error_code no;
    const fs::path to = fs::read_symlink(link, no);
    if (!no) links[place.lexically_normal()] = (place.parent_path() / to).lexically_normal();
  };
  auto walk = [&](const fs::path& from, const fs::path& to, const std::string* shown) {
    for (fs::recursive_directory_iterator it(from, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      const fs::path place = to / it->path().lexically_relative(from);
      std::error_code no;
      if (it->is_symlink(no)) add_link(place, it->path());
      else if (shown && it->is_directory(no)) places.emplace_back(place, *shown);
    }
  };
  walk(prefix, prefix, nullptr);
  for (const auto& r : rules) {
    places.emplace_back(r.folder, r.shown);
    for (const auto& f : r.files) {
      const fs::path place = f.has_filename() ? fs::path(r.folder) / (r.rename.empty() ? f.filename() : fs::path(r.rename)) : fs::path(r.folder);
      if (f.has_filename() && fs::is_symlink(f, ec)) {
        add_link(place, f);
      } else if (r.folders && fs::is_directory(f, ec)) {
        places.emplace_back(place, r.shown);
        walk(f.has_filename() ? f : f.parent_path(), place, &r.shown);
      }
    }
  }
  std::vector<std::string> bad;
  if (links.empty()) return bad;
  for (const auto& [place, shown] : places) {
    fs::path p = place.lexically_normal();
    for (int i = 0; i < 40 && is_inside(p, prefix); ++i) {
      // The shortest one is followed first, as the system does.
      const auto link = std::find_if(links.begin(), links.end(), [&](const auto& l) { return is_inside(p, l.first); });
      if (link == links.end()) break;
      p = (link->second / p.lexically_relative(link->first)).lexically_normal();
    }
    if (!is_inside(p, prefix)) bad.push_back(shown + " (through a symbolic link to " + p.generic_string() + ")");
  }
  return bad;
}

}  // namespace

std::vector<std::string> outside_destinations(const fs::path& build, const fs::path& prefix) {
  std::vector<std::string> bad;
  std::vector<InstallRule> rules;
  std::vector<fs::path> todo{build / "cmake_install.cmake"};
  std::set<fs::path> seen;
  while (!todo.empty()) {
    fs::path p = todo.back();
    todo.pop_back();
    if (!seen.insert(p).second || !is_file(p)) continue;
    // One of install(SCRIPT), or a file that it includes. What it installs itself
    // is not looked at, only if it changes the folder for all the others.
    const bool script = p.filename() != "cmake_install.cmake";
    // Custom install code may build the destination step by step.
    std::map<std::string, std::string> vars{{"CMAKE_INSTALL_PREFIX", prefix.generic_string()}};
    auto expand = [&](std::string s) {
      s = replace_all(std::move(s), "$ENV{DESTDIR}", "");  // run() removes this variable
      for (const auto& [name, value] : vars)
        s = replace_all(std::move(s), "${" + name + "}", value);
      // A variable can double itself again and again. No path is that long.
      if (s.size() > 10000) s = "$";
      return s;
    };
    vars["CMAKE_CURRENT_LIST_DIR"] = p.parent_path().generic_string();
    bool unset = false;  // after if(NOT DEFINED CMAKE_INSTALL_PREFIX), which is never so
    for (const auto& c : parse_cmake(read_file(p))) {
      const bool never = std::exchange(unset, c.name == "if" && c.args == std::vector<std::string>{"NOT", "DEFINED", "CMAKE_INSTALL_PREFIX"});
      if (!(never && c.name == "set") && moves_install(c, prefix, expand)) bad.push_back(c.name + "(" + join(c.args, " ") + ")");
      if (c.name == "set" && c.args.size() == 2 && c.args[0] != "CMAKE_INSTALL_PREFIX")
        vars[c.args[0]] = expand(c.args[1]);
      if (c.name == "include" && !c.args.empty())
        if (const fs::path next = expand(c.args[0]); next.is_absolute()) todo.push_back(next);
      if (script) continue;
      if (c.name != "file" || c.args.size() < 3 || c.args[0] != "INSTALL") continue;
      auto d = std::find(c.args.begin(), c.args.end(), "DESTINATION");
      if (d == c.args.end() || ++d == c.args.end()) continue;
      std::string dest = expand(*d);
      if (contains(dest, "$") || !is_inside(dest, prefix)) {
        bad.push_back(*d);
        continue;
      }
      InstallRule rule{*d, dest, "", std::find(c.args.begin(), c.args.end(), "DIRECTORY") != c.args.end(), {}};
      for (auto f = std::find(c.args.begin(), c.args.end(), "FILES"); f != c.args.end(); ++f)
        if (fs::path(*f).is_absolute()) rule.files.emplace_back(*f);
      // CMake puts it after the folder as it is, so it can leave that again.
      if (auto name = std::find(c.args.begin(), c.args.end(), "RENAME"); name != c.args.end() && ++name != c.args.end()) {
        const std::string file = expand(*name);
        if (contains(file, "${") || contains(file, "$ENV{") || !is_inside(dest + "/" + file, prefix)) bad.push_back(*d + "/" + *name);
        rule.rename = file;
      }
      rules.push_back(std::move(rule));
    }
  }
  for (auto& r : through_links(rules, prefix)) bad.push_back(std::move(r));
  std::sort(bad.begin(), bad.end());
  bad.erase(std::unique(bad.begin(), bad.end()), bad.end());
  return bad;
}

std::map<std::string, std::vector<std::string>> left_out_components(const fs::path& build) {
  std::map<std::string, std::vector<std::string>> out;
  std::vector<fs::path> todo{build / "cmake_install.cmake"};
  std::set<fs::path> seen;
  while (!todo.empty()) {
    const fs::path p = todo.back();
    todo.pop_back();
    if (!seen.insert(p).second || !fs::exists(p)) continue;
    // if(CMAKE_INSTALL_COMPONENT STREQUAL "dev"), and the others end with OR NOT CMAKE_INSTALL_COMPONENT
    std::string component;
    int depth = 0;
    for (const auto& c : parse_cmake(read_file(p))) {
      if (c.name == "include" && !c.args.empty() && c.args[0].ends_with("cmake_install.cmake")) todo.emplace_back(c.args[0]);
      if (c.name == "if" && ++depth == 1 && c.args.size() == 3 && c.args[1] == "STREQUAL") {
        if (c.args[0] == "CMAKE_INSTALL_COMPONENT") component = c.args[2];
        if (c.args[0] == "x${CMAKE_INSTALL_COMPONENT}x" && c.args[2].size() > 2) component = c.args[2].substr(1, c.args[2].size() - 2);  // CMake 3.20
      }
      if (c.name == "endif" && --depth == 0) component.clear();
      if (component.empty() || c.name != "file" || c.args.empty() || c.args[0] != "INSTALL") continue;
      auto& files = out[component];
      for (auto f = std::find(c.args.begin(), c.args.end(), "FILES"); f != c.args.end(); ++f)
        if (fs::path(*f).is_absolute()) files.push_back(*f);
    }
  }
  return out;
}

std::string cache_value(const fs::path& build, std::string_view name) {
  for (const auto& line : split_lines(read_file(build / "CMakeCache.txt")))
    if (line.starts_with(name) && line.size() > name.size() && line[name.size()] == ':')
      return line.substr(std::min(line.find('='), line.size() - 1) + 1);
  return {};
}

// CMAKE_CONFIGURATION_TYPES does not tell, because some projects set it for
// every generator.
bool several_configs(const fs::path& build) {
  const std::string name = cache_value(build, "CMAKE_GENERATOR");
  return contains(name, "Visual Studio") || contains(name, "Multi-Config") || contains(name, "Xcode");
}

std::vector<std::string> disabled_install_options(const fs::path& build) {
  std::vector<std::string> out;
  for (const auto& line : split_lines(read_file(build / "CMakeCache.txt"))) {
    size_t colon = line.find(":BOOL="), eq = line.find('=');
    if (colon == line.npos || line.starts_with("CMAKE_")) continue;
    std::string name = line.substr(0, colon), value = lower(line.substr(eq + 1));
    if (contains(lower(name), "install") && (value == "off" || value == "0" || value == "false" || value == "no"))
      out.push_back(name);
  }
  return out;
}
