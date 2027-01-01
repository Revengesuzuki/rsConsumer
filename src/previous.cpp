// SPDX-License-Identifier: GPL-3.0-or-later
#include "previous.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <utility>

#include "check.h"
#include "cmake_files.h"
#include "commands.h"
#include "compiler.h"
#include "consumer.h"
#include "header_files.h"

namespace {

using Names = std::vector<std::string>;

constexpr std::string_view kMark = "@previous|";
constexpr const char* kNobody = "rsconsumer_no_such_component";
constexpr size_t kMostHeaders = 25;     // that are compiled for one target
constexpr size_t kMostComponents = 12;  // that are tried one by one

bool has(const Names& all, const std::string& one) { return std::find(all.begin(), all.end(), one) != all.end(); }

void add_new(Names& to, const Names& more) {
  for (const auto& m : more)
    if (!has(to, m)) to.push_back(m);
}

// A name that can stand in a CMake file without quotes or escapes.
bool plain(const std::string& s) {
  return !s.empty() && s.size() < 200 && std::all_of(s.begin(), s.end(), [](char c) { return name_char(c) || c == '-' || c == '.' || c == '+'; });
}

// The part behind the last ::
std::string last_part(const std::string& target) {
  const size_t at = target.rfind("::");
  return lower(at == target.npos ? target : target.substr(at + 2));
}

bool sounds_private(const std::string& name) {
  const std::string s = lower(name);
  for (std::string_view word : {"internal", "private", "detail", "impl"})
    if (contains(s, word)) return true;
  return false;
}

// 1 and 2 for 1.2.3
std::pair<long, long> major_minor(const std::string& version) {
  const size_t dot = version.find('.');
  return {std::strtol(version.c_str(), nullptr, 10), dot == version.npos ? 0 : std::strtol(version.c_str() + dot + 1, nullptr, 10)};
}

bool version_known(const std::string& v) { return !v.empty() && v[0] >= '0' && v[0] <= '9'; }

// Negative if a is the lower one.
int compare_versions(const std::string& a, const std::string& b) {
  const char *x = a.c_str(), *y = b.c_str();
  while (*x || *y) {
    char *after_x, *after_y;
    const long i = std::strtol(x, &after_x, 10), k = std::strtol(y, &after_y, 10);
    if (i != k) return i < k ? -1 : 1;
    if (after_x == x && after_y == y) return 0;  // no numbers any more
    x = *after_x == '.' ? after_x + 1 : after_x;
    y = *after_y == '.' ? after_y + 1 : after_y;
  }
  return 0;
}

// A new major version, or for 0.x a new minor one. Consumers expect changes then.
bool breaking_step(const std::string& before, const std::string& now) {
  if (!version_known(before) || !version_known(now)) return false;
  const auto [a, b] = major_minor(before);
  const auto [c, d] = major_minor(now);
  return c > a || (a == 0 && c == 0 && d > b);
}

std::string list_some(const Names& all, size_t most) {
  Names first(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(std::min(all.size(), most)));
  return join(first, ", ") + (all.size() > most ? " and " + std::to_string(all.size() - most) + " more" : "");
}

// One of the two versions, installed.
struct Side {
  Side(const Options& o, Workspace& w) : opt(o), ws(w), lab(o, w) {}
  const Options& opt;
  Workspace& ws;
  ConsumerLab lab;
};

class Comparison {
 public:
  Comparison(const Options& before_opt, Workspace& before, const Options& now_opt, Workspace& now) : before_(before_opt, before), now_(now_opt, now) {}

  Report run() {
    // Both where they were installed. Packages that break when they are moved are
    // the business of the check of the installed library.
    before_.ws.arrange(Workspace::Layout::OldPrefix);
    now_.ws.arrange(Workspace::Layout::OldPrefix);
    const auto configs = package_configs(before_.ws.prefix());
    if (configs.empty()) throw CheckStopped("the previous version installs no CMake package, so there is nothing to compare");
    several_ = configs.size() > 1;
    std::set<std::string> seen;
    bool breaking = false;
    for (auto c : configs) {
      if (interrupted()) break;
      const auto& wanted = before_.opt.packages;
      if (const auto name = std::find_if(wanted.begin(), wanted.end(), [&](const auto& w) { return lower(w) == lower(c.name); }); name != wanted.end()) c.name = *name;
      else if (!wanted.empty()) continue;
      if (seen.insert(c.name).second) package(c);
      breaking = breaking || expected_;
    }
    expected_ = breaking;  // a .pc file belongs to all of them
    if (seen.empty()) throw CheckStopped("the previous version has no package " + join(before_.opt.packages, ", "));
    pc_files();
    return std::move(report_);
  }

 private:
  std::string pretty(std::string s) const { return now_.ws.pretty(before_.ws.pretty(std::move(s))); }

  Names errors(const Side& side, const RunResult& r) const {
    Names out = error_lines(side.ws, r);
    for (auto& l : out) l = pretty(std::move(l));
    return out;
  }

  // What the previous version had and this one has not. private_part is true if
  // consumers have probably never used it.
  void lose(const char* kind, const std::string& subject, const std::string& message, Names evidence, bool private_part = false) {
    ++lost_;
    report_.add({expected_ || private_part ? Level::Note : Level::Error, kind, subject, message, std::move(evidence)});
  }

  // Targets by their names in the files of the package. CMake lists no aliases.
  static Names names_in_files(const Side& side) {
    Names out;
    for (const char* command : {"add_library", "add_executable"})
      for (const auto& t : exported_targets(side.ws.prefix(), command)) add_new(out, {t.name});
    for (const auto& p : list_files(side.ws.prefix()))
      if (p.extension() == ".cmake")
        for (const auto& c : parse_cmake(read_file(p)))
          if (c.name == "add_library" && c.args.size() == 3 && c.args[1] == "ALIAS" && !contains(c.args[0], "$") && !contains(c.args[0], "\"")) add_new(out, {c.args[0]});
    return out;
  }

  // The version that the package says, or else the one of the project.
  static std::string version_of(const Side& side, const Probe& p) {
    if (version_known(p.version)) return p.version;
    return side.ws.own_prefix() ? cache_value(side.ws.build_now(), "CMAKE_PROJECT_VERSION") : std::string();
  }

  void package(PackageConfig pkg) {
    step(now_.opt, "comparing package " + pkg.name);
    const std::string find = "find_package(" + pkg.name + ")";
    expected_ = false;
    lost_ = 0;
    const Names old_names = names_in_files(before_);
    Names all_names = names_in_files(now_);
    add_new(all_names, old_names);
    Probe old = before_.lab.probe(pkg, old_names, false);
    if (!old.found && !before_.opt.components.empty()) {
      pkg.components = false;
      old = before_.lab.probe(pkg, old_names, false);
    }
    const Names components = known_components(pkg);
    if (!old.found && components.empty()) {
      report_.add({Level::Unchecked, "previous-version", find, "did not work with the previous version either, so nothing was compared.", errors(before_, old.run)});
      return;
    }
    if (!old.found) {
      // It loads only with a component. Any will do to see the version.
      pkg.ask = components.front();
      old = before_.lab.probe(pkg, old_names, false);
      if (!old.found) return;
    }
    // Without targets, consumers link to what the variables name.
    if (old.targets.empty() && !(old.library_variables.empty() && old.include_variables.empty())) {
      PackageConfig with = pkg;
      with.target_of_variables = old.library_variables.empty() ? old.include_variables.front().first : old.library_variables.front();
      if (Probe p = before_.lab.probe(with, old_names, false); p.found) {
        pkg = with;
        old = std::move(p);
      }
    }
    PackageConfig same = pkg;
    same.file.clear();
    const Probe now = now_.lab.probe(same, all_names, false);
    const std::string was = version_of(before_, old), is = version_of(now_, now);
    expected_ = breaking_step(was, is);
    if (version_known(was) && version_known(is)) report_.versions.push_back(pkg.name + ": " + was + " before, " + is + " now");
    if (now.found) {
      report_.compared = true;
      const bool accepted = old_version(pkg, same, old, now);
      const bool empty = pkg.ask.empty() && variables(pkg, same, old);
      if (!empty || pkg.target_of_variables.empty()) targets(pkg, same, old, now, {});
      if (pkg.ask.empty()) functions(pkg, same);
      more_components(pkg, same, components, old_names, all_names);
      dependencies(old, now);
      if (expected_ && lost_ && accepted)
        report_.add({Level::Note, "accepts-old-version", "find_package(" + pkg.name + " " + old.version + ")",
                     "still gets this version, although it lacks what the notes here name. With SameMajorVersion in the version file, CMake would not take it.", {}});
    } else {
      gone(pkg, old, now);
    }
    if (expected_ && lost_)
      report_.add({Level::Note, "new-major-version", pkg.name,
                   "goes from " + was + " to " + is + ". Consumers expect changes after such a step, so what they lose is only a note.", {}});
  }

  void gone(const PackageConfig& pkg, const Probe& old, const Probe& now) {
    const std::string find = "find_package(" + pkg.name + ")";
    const Names missing = packages_not_found(now.run.output, pkg.name);
    const auto configs = package_configs(now_.ws.prefix());
    auto ours = [&](const std::string& name) {
      const auto before = package_configs(before_.ws.prefix());
      return std::any_of(configs.begin(), configs.end(), [&](const auto& c) { return lower(c.name) == lower(name); }) ||
             std::any_of(before.begin(), before.end(), [&](const auto& c) { return lower(c.name) == lower(name); });
    };
    if (!missing.empty() && std::none_of(missing.begin(), missing.end(), ours)) {
      report_.add({Level::Unchecked, "dependency-not-here", find, "asks for " + join(missing, ", ") + " now, which is not on this machine.", errors(now_, now.run)});
      return;
    }
    report_.compared = true;
    for (const auto& t : old.targets) report_.unusable.push_back(t.name + " (package " + pkg.name + ")");
    const bool there = std::any_of(configs.begin(), configs.end(), [&](const auto& c) { return lower(c.name) == lower(pkg.name); });
    if (there && !now.run.ok()) {
      lose("package-breaks", find, "worked with the previous version, and stops with an error now.", errors(now_, now.run));
      return;
    }
    Names others;
    for (const auto& c : configs)
      if (std::none_of(old.targets.begin(), old.targets.end(), [&](const auto& t) { return t.name == c.name; })) add_new(others, {c.name});
    lose("lost-package", find,
         "worked with the previous version. Now " +
             (others.empty() ? std::string("no CMake package is installed.") : "the installed package" + std::string(others.size() == 1 ? " is " : "s are ") + list_some(others, 5) + "."), {});
  }

  // The version file of a package, without its folder.
  static std::string version_text(const Side& side, const Probe& p, const std::string& name) {
    const fs::path dir = (side.ws.prefix() / p.config).parent_path();
    for (const std::string& file : {name + "ConfigVersion.cmake", lower(name) + "-config-version.cmake", name + "-config-version.cmake"})
      if (is_file(dir / file)) return read_file(dir / file);
    return {};
  }

  // Whoever has written the old version into find_package goes on with it. Returns
  // false if CMake refuses this version then.
  bool old_version(PackageConfig pkg, PackageConfig same, const Probe& old, const Probe& now) {
    pkg.version = same.version = old.version;
    if (!version_known(old.version) || old.version.find_first_not_of("0123456789.") != old.version.npos || !before_.lab.probe(pkg, {}, false).found) return false;
    if (now_.lab.probe(same, {}, false).found) return true;
    if (expected_) return false;  // as it should be
    const std::string find = "find_package(" + pkg.name + " " + old.version + ")";
    std::string rules = version_text(now_, now, pkg.name);
    if (rules.empty() || !version_known(now.version)) {
      lose("lost-version", find, "worked with the previous version. This one has no version file with a version in it, so CMake refuses every request with a number.", {});
    } else if (compare_versions(now.version, old.version) < 0) {
      lose("lost-version", find, "is refused, because this version is " + now.version + " and that is lower than the previous one.", {});
    } else {
      const bool always = replace_all(version_text(before_, old, pkg.name), old.version, now.version) == rules;
      lose("lost-version", find, "is refused by the version file of " + now.version + "." + (always ? " The version file of the previous version has the same rule, so consumers may know it." : ""), {}, always);
    }
    return false;
  }

  static bool only_a_program(const ProbedTarget& t) { return t.type == "MODULE_LIBRARY" || (t.type == "EXECUTABLE" && !t.takes_plugins); }

  // A library that others need only to link, and that gives nothing else.
  bool private_part(const ProbedTarget& t) const {
    bool only_linked = false;
    for (const auto& e : exported_targets(before_.ws.prefix())) {
      if (has(e.links, t.name)) return false;
      only_linked = only_linked || has(e.linker_only, t.name);
    }
    return only_linked && t.include_dirs.empty();
  }

  // way is empty, or says how a consumer gets these targets.
  void targets(const PackageConfig& pkg, const PackageConfig& same, const Probe& old, const Probe& now, const std::string& way) {
    const std::string in_package = " (package " + pkg.name + way + ")";
    std::set<std::string> there;
    for (const auto& t : now.targets) there.insert(t.name);
    Names fresh;  // targets that the previous version did not have
    for (const auto& t : now.targets)
      if (std::none_of(old.targets.begin(), old.targets.end(), [&](const auto& o) { return o.name == t.name; })) add_new(fresh, {t.name});
    std::vector<ProbedTarget> both;
    for (const auto& t : old.targets) {
      if (!handled_.insert(t.name).second) continue;
      if (there.count(t.name)) {
        if (!only_a_program(t)) both.push_back(t);
        else report_.usable.push_back(t.name + in_package);
        continue;
      }
      Names similar;
      for (const auto& f : fresh)
        if (last_part(f) == last_part(t.name)) similar.push_back(f);
      if (similar.empty()) similar = fresh;
      report_.unusable.push_back(t.name + in_package);
      const bool hidden = private_part(t);
      lose("lost-target", t.name,
           "was there after find_package(" + pkg.name + ")" + way + " with the previous version, and is not there now." +
               (hidden ? " Other targets needed it only to link, so consumers have probably not named it."
                : similar.empty() ? "" : " New in this version: " + list_some(similar, 4) + "."), {}, hidden || sounds_private(t.name));
    }
    if (both.empty() || interrupted()) return;
    Names names;
    for (const auto& t : both) names.push_back(t.name);
    step(now_.opt, "building consumers with both versions");
    const auto with_old = build_each(before_, pkg, names), with_now = build_each(now_, same, names);
    for (size_t i = 0; i < names.size(); ++i) {
      if (!with_old[i].run.ok()) {
        report_.add({Level::Unchecked, "previous-version", "target " + names[i], "did not work with the previous version, so it was not compared.", errors(before_, with_old[i].run)});
        continue;
      }
      if (!with_now[i].run.ok()) {
        report_.unusable.push_back(names[i] + in_package);
        lose("target-breaks", names[i], "worked for a consumer of the previous version, and does not work now.", errors(now_, with_now[i].run));
        continue;
      }
      report_.usable.push_back(names[i] + in_package);
      headers(pkg, names[i], with_old[i].compile_command, with_now[i].compile_command, old.version);
      standard(names[i]);
    }
  }

  // All in one project, and one by one if that fails.
  static std::vector<TargetBuild> build_each(Side& side, const PackageConfig& pkg, const Names& names) {
    auto out = side.lab.build(pkg, names, false);
    if (names.size() < 2 || out.front().run.ok()) return out;
    for (size_t i = 0; i < names.size() && !interrupted(); ++i) out[i] = side.lab.build(pkg, {names[i]}, false).front();
    return out;
  }

  struct Header {
    fs::path file;  // in the previous version
    Names names;    // how consumers can write it, the longest first
  };

  // The headers that consumers of a target can include, those near the top first.
  std::vector<Header> headers_before(const PackageConfig& pkg, const std::vector<std::string>& command) const {
    std::map<fs::path, Names> found;
    for (const auto& dir : prefix_dirs(before_.ws, {command}))
      for (const auto& p : list_files(dir)) {
        const fs::path rel = p.lexically_relative(dir);
        const std::string name = rel.generic_string();
        if (!(main_header(p) || (!p.has_extension() && !include_lines(read_file(p)).empty())) || private_header(rel) || third_party(rel) || name.find_first_of("\">\n\\") != name.npos) continue;
        // In a prefix that packages share it can belong to another one.
        if (!before_.ws.own_prefix() && several_ && !contains(lower(name), lower(pkg.name))) continue;
        found[p].push_back(name);
      }
    std::vector<Header> out;
    for (auto& [file, names] : found) {
      std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.size() != b.size() ? a.size() > b.size() : a < b; });
      out.push_back({file, names});
    }
    auto depth = [](const Header& h) { return std::count(h.names[0].begin(), h.names[0].end(), '/'); };
    std::stable_sort(out.begin(), out.end(), [&](const auto& a, const auto& b) { return depth(a) < depth(b); });
    return out;
  }

  static std::string include(const std::string& name) { return "#include <" + name + ">"; }

  // One header is named in the subject. More of them are listed below the target.
  void lose_headers(const char* kind, const std::string& target, const Names& names, const std::string& one, const std::string& many, Names evidence, bool only_note) {
    if (names.empty()) return;
    if (names.size() == 1) return lose(kind, include(names[0]), one, std::move(evidence), only_note);
    evidence.insert(evidence.begin(), "<" + list_some(names, 8) + ">");
    lose(kind, target, many, std::move(evidence), only_note);
  }

  void headers(const PackageConfig& pkg, const std::string& target, const std::vector<std::string>& old_command, const std::vector<std::string>& new_command, const std::string& version) {
    if (old_command.empty() || new_command.empty()) return;
    const auto dirs = include_dirs(new_command);
    auto reached = [&](const std::string& name) {
      for (const auto& d : dirs)
        if (is_file(d / name)) return d / name;
      return fs::path();
    };
    const Compiler with_old{before_.ws}, with_new{now_.ws};
    const auto old_flags = compile_flags(old_command), new_flags = compile_flags(new_command);
    const auto files_now = list_files(now_.ws.prefix());
    Names lost, lost_not_alone, not_compiled, places, other_path;
    std::map<std::string, Names> broken;  // by the error
    std::map<std::string, Names> outputs;
    size_t compiled = 0;
    for (const auto& h : headers_before(pkg, old_command)) {
      if (interrupted()) return;
      Names here;
      fs::path file;
      for (const auto& n : h.names)
        if (const fs::path p = reached(n); !p.empty()) {
          here.push_back(n);
          if (file.empty()) file = p;
        }
      // A folder such as toy-1.2 is meant to change its name.
      Names old_ways = h.names;
      std::erase_if(old_ways, [&](const auto& n) { return !has(here, n) && version_known(version) && contains(n, version) && h.names.size() > 1; });
      if (here.empty()) {
        const std::string name = old_ways.empty() ? h.names.front() : old_ways.front();
        if (!lost_headers_.insert(name).second) continue;
        const bool enough = lost.size() + lost_not_alone.size() >= kMostHeaders;
        const bool alone = !enough && with_old.compile(old_flags, h.file, "c++").ok();
        (enough ? not_compiled : alone ? lost : lost_not_alone).push_back(name);
        if (alone && places.size() < 4)
          for (const auto& p : files_now)
            if (p.filename() == h.file.filename() && places.size() < 4) places.push_back("<" + name + "> may be " + pretty(p.generic_string()) + " now");
        continue;
      }
      for (const auto& n : old_ways)
        if (!has(here, n) && lost_headers_.insert(n).second) other_path.push_back("<" + n + "> and <" + here.front() + ">");
      if (compiled == kMostHeaders || !compiled_.insert(h.file).second) continue;
      ++compiled;
      const auto r = with_new.compile(new_flags, file, "c++");
      if (r.ok() || !with_old.compile(old_flags, h.file, "c++").ok()) continue;
      const std::string error = first_error(r.output);
      const std::string what = error.substr(std::min(error.find("error"), error.size()));
      broken[what].push_back(here.front());
      if (outputs[what].empty()) outputs[what] = errors(now_, r);
    }
    add_new(lost.empty() ? lost_not_alone : lost, not_compiled);
    lose_headers("lost-header", target, lost, "worked for those that link to " + target + " with the previous version, and the file is not found now.",
                 std::to_string(lost.size()) + " headers that its consumers could include are not found any more.", places, false);
    lose_headers("lost-header", target, lost_not_alone, "is not there any more. It did not compile alone, so consumers have probably not included it themselves.",
                 std::to_string(lost_not_alone.size()) + " headers are not there any more. They did not compile alone, so consumers have probably not included them themselves.", {}, true);
    if (!other_path.empty())
      lose("lost-header", target, "gives other include folders than before. The first name worked and is not found now, but the file is there by the second one.",
           Names(other_path.begin(), other_path.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(other_path.size(), 8))), true);
    for (const auto& [what, names] : broken)
      lose("header-breaks", include(names[0]) + (names.size() > 1 ? " and " + std::to_string(names.size() - 1) + " more" : ""),
           "compiled for those that link to " + target + " with the previous version, and " + (names.size() > 1 ? "they do" : "it does") + " not now.", outputs[what]);
  }

  // The C++ standard that a target asks its consumers for, 0 if none.
  static int asked_standard(const Side& side, const std::string& target) {
    int out = 0;
    for (const auto& t : exported_targets(side.ws.prefix()))
      if (t.name == target)
        for (const auto& f : t.features)
          if (f.starts_with("cxx_std_")) out = std::max(out, std::atoi(f.c_str() + 8) % 90);  // 98 is the oldest
    return out;
  }

  void standard(const std::string& target) {
    const int was = asked_standard(before_, target), is = asked_standard(now_, target);
    if (is > was)
      report_.add({Level::Note, "newer-standard", target, "asks its consumers for C++" + std::to_string(is) + ", and " +
                   (was ? "the previous version for C++" + std::to_string(was) : std::string("the previous version for none")) + ".", {}});
  }

  // The lines that a project has printed with our mark.
  static Names marked(const RunResult& r) {
    Names out;
    for (const auto& line : split_lines(r.output))
      if (const size_t at = line.find(kMark); at != line.npos) out.push_back(trim(std::string_view(line).substr(at + kMark.size())));
    return out;
  }

  static std::string mark(const std::string& text) { return "message(STATUS \"" + std::string(kMark) + text + "\")\n"; }

  static std::vector<fs::path> cmake_files_of(const PackageConfig& pkg) {
    std::vector<fs::path> out;
    for (const auto& p : list_files(pkg.file.parent_path()))
      if (p.extension() == ".cmake") out.push_back(p);
    return out;
  }

  void functions(const PackageConfig& pkg, const PackageConfig& same) {
    Names names;
    // Every file made by configure_package_config_file has the first two.
    const Names not_ours{"set_and_check", "check_required_components", "find_dependency"};
    for (const auto& p : cmake_files_of(pkg))
      for (const auto& c : parse_cmake(read_file(p)))
        if ((c.name == "function" || c.name == "macro") && !c.args.empty() && plain(c.args[0]) && c.args[0][0] != '_' && !has(not_ours, lower(c.args[0]))) add_new(names, {c.args[0]});
    if (names.empty()) return;
    const std::string ask = "foreach(f IN ITEMS " + join(names, " ") + ")\n  if(COMMAND ${f})\n    " + mark("${f}") + "  endif()\nendforeach()\n";
    const Names was = marked(before_.lab.ask(pkg, ask)), is = marked(now_.lab.ask(same, ask));
    for (const auto& f : was)
      if (!has(is, f)) lose("lost-function", f + "()", "is a CMake function or macro that the previous version gave to its consumers. It is not there now.", {}, sounds_private(f));
  }

  static bool usual_variable(const std::string& name) {
    for (std::string_view end : {"_INCLUDE_DIRS", "_INCLUDE_DIR", "_LIBRARIES", "_LIBS", "_LIBRARY"})
      if (name.ends_with(end)) return true;
    return false;
  }

  // True if one that consumers use for headers and libraries is lost.
  bool variables(const PackageConfig& pkg, const PackageConfig& same, const Probe& old) {
    Names names;
    for (const auto& [name, dirs] : old.include_variables) add_new(names, {name});
    add_new(names, old.library_variables);
    for (const auto& c : parse_cmake(read_file(pkg.file)))
      if ((c.name == "set" || c.name == "set_and_check") && c.args.size() > 1 && plain(c.args[0]) && lower(c.args[0]).starts_with(lower(pkg.name) + "_") &&
          !c.args[0].ends_with("_FOUND") && !c.args[0].ends_with("_MESSAGE") && !contains(c.args[0], "VERSION") && !contains(c.args[0], "_FIND_"))
        add_new(names, {c.args[0]});
    std::erase_if(names, [](const auto& n) { return !plain(n); });
    if (names.empty()) return false;
    const std::string ask = "foreach(v IN ITEMS " + join(names, " ") + ")\n  if(NOT \"${${v}}\" STREQUAL \"\")\n    " + mark("${v}") + "  endif()\nendforeach()\n";
    const Names was = marked(before_.lab.ask(pkg, ask)), is = marked(now_.lab.ask(same, ask));
    Names others;
    bool usual = false;
    for (const auto& v : was) {
      if (has(is, v)) continue;
      if (usual_variable(v)) {
        usual = true;
        lose("lost-variable", v, "was set by the previous version, and is empty now. CMake says nothing about that, and consumers that use it lack what was in it.", {});
      } else {
        others.push_back(v);
      }
    }
    if (!others.empty())
      lose("lost-variable", list_some(others, 8), std::string(others.size() == 1 ? "was" : "were") + " set by the previous version, and not by this one. It may never have been meant for consumers.", {}, true);
    return usual;
  }

  // The components that the previous version takes, if it refuses others.
  Names known_components(const PackageConfig& pkg) {
    bool reads = false;
    Names strong, weak;
    auto words = [](const std::string& s) {
      Names out;
      std::string word;
      for (const char c : s + ";") {
        if (name_char(c) || c == '-' || c == '.' || c == '+') word += c;
        else if (!word.empty()) out.push_back(std::exchange(word, {}));
      }
      return out;
    };
    for (const auto& p : cmake_files_of(pkg)) {
      const std::string text = read_file(p);
      reads = reads || contains(replace_all(text, "${_NAME}_FIND_COMPONENTS", ""), "FIND_COMPONENTS") || contains(text, "FIND_REQUIRED_") || contains(text, "check_required_components(" + pkg.name);
      for (const auto& c : parse_cmake(text))
        if (c.name == "set" || c.name == "list" || c.name == "if" || c.name == "elseif" || c.name == "foreach")
          for (const auto& a : c.args)
            if (weak.size() < 300 && !contains(a, "$") && a.size() < 1000) add_new(weak, words(a));
      // toy-net-targets.cmake and toyNetConfig.cmake
      std::string stem = p.stem().generic_string();
      for (std::string_view end : {"Targets", "-targets", "_targets", "Config", "-config", "_config"})
        if (stem.ends_with(end)) stem.resize(stem.size() - end.size());
      if (lower(stem).starts_with(lower(pkg.name))) stem = stem.substr(pkg.name.size());
      while (!stem.empty() && !name_char(stem[0])) stem.erase(0, 1);
      if (stem[0] == '_') stem.erase(0, 1);
      if (plain(stem)) add_new(strong, {stem, lower(stem)});
    }
    if (!reads) return {};
    for (const auto& t : names_in_files(before_))
      if (const size_t at = t.rfind("::"); at != t.npos && plain(t.substr(at + 2))) add_new(strong, {t.substr(at + 2)});
    Names all = strong;
    add_new(all, weak);
    std::erase_if(all, [](const auto& w) { return !plain(w) || has({"TRUE", "FALSE", "ON", "OFF", "NOT", "AND", "OR", "IN_LIST", "STREQUAL", "MATCHES", "APPEND", "IN", "LISTS", "ITEMS"}, w); });
    if (all.size() > 150) all.resize(150);
    const Names taken = takes(before_, pkg, all);
    if (!taken.empty() && !has(taken, kNobody)) return taken;
    if (has(taken, kNobody)) return {};  // it takes any name
    // One of the words has stopped the project.
    Names out;
    size_t tried = 0;
    for (const auto& w : strong)
      if (tried++ < kMostComponents && takes_one(before_, pkg, w).ok()) out.push_back(w);
    return out.empty() || takes_one(before_, pkg, kNobody).ok() ? Names() : out;
  }

  // Which of the components the package takes. Has kNobody in it if it takes any
  // name. Empty also if the package stops CMake for one of them.
  static Names takes(Side& side, const PackageConfig& pkg, const Names& components) {
    std::string text = "function(rsconsumer_try c)\n  find_package(" + pkg.name + " CONFIG QUIET COMPONENTS ${c})\n  if(" + pkg.name + "_FOUND)\n    " + mark("${c}") + "  endif()\nendfunction()\n"
                       "foreach(c IN ITEMS " + std::string(kNobody) + " " + join(components, " ") + " " + kNobody + ")\n  rsconsumer_try(${c})\nendforeach()\n";
    const auto r = side.lab.ask_plainly(pkg, text);
    return r.ok() ? marked(r) : Names();
  }

  static RunResult takes_one(Side& side, PackageConfig pkg, const std::string& component) {
    pkg.ask = component;
    return side.lab.ask(pkg, "");
  }

  void more_components(const PackageConfig& pkg, const PackageConfig& same, const Names& components, const Names& old_names, const Names& all_names) {
    if (components.empty()) return;
    const Names still = takes(now_, same, components);
    const bool more_targets = std::any_of(old_names.begin(), old_names.end(), [&](const auto& n) { return !handled_.count(n); });
    size_t tried = 0;
    for (const auto& c : components) {
      if (interrupted()) return;
      if (!has(still, c)) {
        const auto r = takes_one(now_, same, c);
        if (!r.ok() && takes_one(before_, pkg, c).ok()) {
          lose("lost-component", "find_package(" + pkg.name + " COMPONENTS " + c + ")", "worked with the previous version, and is refused now.", errors(now_, r));
          continue;
        }
      }
      if (!more_targets || tried++ == kMostComponents) continue;
      PackageConfig a = pkg, b = same;
      a.ask = b.ask = c;
      const Probe old = before_.lab.probe(a, old_names, false);
      if (std::all_of(old.targets.begin(), old.targets.end(), [&](const auto& t) { return handled_.count(t.name); })) continue;
      if (const Probe now = now_.lab.probe(b, all_names, false); old.found && now.found) targets(a, b, old, now, " with the component " + c);
    }
  }

  // Works if the package is there, but not on every machine that had the previous
  // version.
  void dependencies(const Probe& old, const Probe& now) {
    const Names was = packages_asked_for(before_.ws.prefix() / old.config, false);
    const auto own = package_configs(now_.ws.prefix());
    for (const auto& d : packages_asked_for(now_.ws.prefix() / now.config, false))
      if (!has(was, d) && plain(d) && std::none_of(own.begin(), own.end(), [&](const auto& c) { return lower(c.name) == lower(d); }))
        report_.add({Level::Note, "new-dependency", d, "is looked for by the package now, and was not by the previous version. Consumers need it too.", {}});
  }

  // Everybody who asks pkg-config for the name gets an error.
  void pc_files() {
    if (!before_.opt.packages.empty()) return;
    auto all = [](const Side& side) {
      std::set<std::string> out;
      for (const auto& p : list_files(side.ws.prefix()))
        if (p.extension() == ".pc" && p.parent_path().filename() == "pkgconfig") out.insert(p.filename().generic_string());
      return out;
    };
    const auto was = all(before_), is = all(now_);
    for (const auto& f : was)
      if (!is.count(f))
        lose("lost-pc-file", f, "was installed for pkg-config by the previous version. Now " + (is.empty() ? std::string("there is none.") : "there is " + list_some({is.begin(), is.end()}, 4) + "."), {});
  }

  Side before_, now_;
  Report report_;
  bool several_ = false;   // packages in the previous version
  bool expected_ = false;  // that this version breaks something
  size_t lost_ = 0;        // by the package that is looked at
  std::set<std::string> handled_, lost_headers_;  // targets, and names of headers
  std::set<fs::path> compiled_;
};

// The same options, for the other folder. Relative places start in the source of
// this version, as they do without --previous.
Options for_previous(const Options& opt) {
  Options o = opt;
  const bool source = is_file(opt.previous / "CMakeLists.txt");
  o.source = source ? opt.previous : fs::path();
  o.prefix = source ? fs::path() : opt.previous;
  o.previous = opt.source;
  if (opt.source.empty()) return o;
  for (auto& a : o.cmake_args) {
    const size_t eq = a.find('=');
    if (!a.starts_with("-D") || eq == a.npos) continue;
    const std::string name = a.substr(2, a.find_first_of(":=") - 2);
    if (name != "CMAKE_PREFIX_PATH" && name != "CMAKE_MODULE_PATH" && !name.ends_with("_DIR") && !name.ends_with("_ROOT")) continue;
    Names places;
    const std::string value = a.substr(eq + 1) + ";";
    for (size_t start = 0, end; (end = value.find(';', start)) != value.npos; start = end + 1) {
      const fs::path p = value.substr(start, end - start);
      std::error_code ec;
      const bool ours = !p.empty() && p.is_relative() && !fs::exists(opt.previous / p, ec) && fs::exists(opt.source / p, ec);
      places.push_back(ours ? fs::absolute(opt.source / p).lexically_normal().generic_string() : p.generic_string());
    }
    a = a.substr(0, eq + 1) + join(places, ";");
  }
  return o;
}

}  // namespace

Report check_previous(const Options& opt, std::unique_ptr<Workspace> now) {
  Report r;
  const Options old = for_previous(opt);
  try {
    if (!now) {
      now = std::make_unique<Workspace>(opt);
      if (opt.prefix.empty()) now->build_and_install();
    }
    Workspace before(old);
    if (!old.source.empty()) {
      step(opt, "the previous version");
      try {
        before.build_and_install();
      } catch (const CheckStopped& e) {
        throw CheckStopped("the previous version: " + std::string(e.what()));
      }
    }
    r = Comparison(old, before, opt, *now).run();
    if (interrupted()) r.stopped = "interrupted";
  } catch (const CheckStopped& e) {
    r = Report();
    r.stopped = e.what();
  }
  r.build = "comparison";
  return r;
}
