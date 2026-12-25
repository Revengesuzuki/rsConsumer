// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.h"

#include <algorithm>
#include <iostream>
#include <map>
#include <set>

#include "consumer.h"
#include "includes.h"

namespace {

using Layout = Workspace::Layout;

std::string relative(const Workspace& ws, const fs::path& p) {
  return "<prefix>/" + p.lexically_relative(ws.prefix()).generic_string();
}

// The first error in a CMake or compiler log, without blank lines.
std::vector<std::string> error_lines(const Workspace& ws, const RunResult& r, size_t limit = 8) {
  if (r.timed_out) return {"time limit reached"};
  std::vector<std::string> out;
  bool in = false;
  for (const auto& l : split_lines(r.output)) {
    if (!in && (l.starts_with("CMake Error") || contains(l, "error:") || contains(l, "undefined reference") ||
                contains(l, "cannot find")))
      in = true;
    if (!in || trim(l).empty()) continue;
    if (l.starts_with("Call Stack") || contains(l, "Possible reasons") || l.starts_with("-- ")) break;
    out.push_back(ws.pretty(l));
    if (out.size() == limit) break;
  }
  return out;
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

// Packages CMake says it could not find while loading pkg.
std::vector<std::string> packages_not_found(const std::string& output, const std::string& pkg) {
  std::set<std::string> names;
  std::string s = one_line(output);
  for (std::string_view key : {"configuration file provided by \"", "Could NOT find "})
    for (size_t at = 0; (at = s.find(key, at)) != s.npos;) {
      at += key.size();
      size_t end = s.find_first_of("\" (", at);
      if (end == s.npos) break;
      std::string n = s.substr(at, end - at);
      if (lower(n) != lower(pkg)) names.insert(n);
    }
  return {names.begin(), names.end()};
}

const char* searched_places =
    "find_package looks in <prefix>/{lib,lib64,share}/cmake/<name>*/, <prefix>/{lib,lib64,share}/<name>*/ and a "
    "few more folders named after the package.";

class Checker {
 public:
  Checker(const Options& opt, Workspace& ws) : opt_(opt), ws_(ws), lab_(opt, ws) {}

  Report run() {
    ws_.arrange(Layout::Moved);
    check_leaked_paths(ws_, report_);
    for (const auto& t : exported_targets(ws_.prefix())) names_.push_back(t.name);
    auto configs = select(package_configs(ws_.prefix()));
    for (const auto& c : configs) {
      if (interrupted()) break;
      package(c);
    }
    ws_.arrange(Layout::Moved);
    leftovers();
    headers();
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
                         ws_.pretty(ws_.prefix().string()));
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

  // Another config file in the same folder carries the folder's name, so this
  // one is probably a helper that the main one includes.
  bool looks_like_helper(const PackageConfig& c) const {
    std::string folder = lower(c.file.parent_path().filename().string());
    if (folder.starts_with(lower(c.name))) return false;
    for (const auto& other : package_configs(c.file.parent_path()))
      if (other.file != c.file && folder.starts_with(lower(other.name))) return true;
    return false;
  }

  PackageConfig here(PackageConfig c, const fs::path& rel) const {
    c.file = ws_.prefix() / rel;
    return c;
  }

  void package(const PackageConfig& moved) {
    const fs::path rel = moved.file.lexically_relative(ws_.prefix());
    ws_.arrange(Layout::Moved);
    bool hint = false;
    Layout works = Layout::Moved;
    Probe p = lab_.probe(moved, names_, false);
    if (!p.found) {
      Probe hinted = lab_.probe(moved, names_, true);
      if (hinted.found) {
        hint = true;
        report_.add({Level::Error, "config-not-found", "find_package(" + moved.name + ")",
                     relative(ws_, moved.file) + " is not where find_package looks for \"" + moved.name +
                         "\". It loads only when the consumer sets HINTS or " + moved.name + "_DIR. " + searched_places,
                     error_lines(ws_, p.run, 3)});
        p = std::move(hinted);
      } else if (looks_like_helper(moved)) {
        report_.add({Level::Unchecked, "config-file", relative(ws_, moved.file),
                     "looks like a helper of another package and does not load alone.", {}});
        return;
      } else if (!retry_package(moved, rel, hinted, p, works)) {
        return;
      }
    }

    // Where the package loads now decides where its targets are built.
    ws_.arrange(works);
    PackageConfig pkg = here(moved, rel);
    std::vector<std::string> usable;
    std::vector<ProbedTarget> targets;
    for (auto& t : p.targets) {
      if (!handled_.insert(t.name).second) continue;
      if (t.type == "EXECUTABLE" || t.type == "MODULE_LIBRARY") continue;
      usable.push_back(t.name);
      targets.push_back(std::move(t));
    }
    for (const auto& v : p.include_variables)
      if (is_inside(v, ws_.prefix())) variable_dirs_ = true;
    if (targets.empty()) {
      if (p.targets.empty() && p.include_variables.empty() && forgets_targets(pkg)) return;
      if (p.targets.empty())
        report_.add({Level::Unchecked, "no-targets", "package " + moved.name,
                     "loads, but defines no library target of its own, so there was nothing to link.", {}});
      return;
    }

    auto together = lab_.build(pkg, usable, hint);
    if (together.front().run.ok()) {
      for (size_t i = 0; i < usable.size(); ++i) accept(moved.name, targets[i], together[i], works);
      return;
    }
    for (size_t i = 0; i < usable.size() && !interrupted(); ++i) {
      ws_.arrange(works);
      auto one = lab_.build(here(moved, rel), {usable[i]}, hint).front();
      if (one.run.ok())
        accept(moved.name, targets[i], one, works);
      else
        target_failed(moved, rel, targets[i], one, hint, works);
    }
  }

  // The config file loads, but never includes the targets file next to it.
  bool forgets_targets(const PackageConfig& pkg) {
    std::string text = read_file(pkg.file);
    // Every file made by configure_package_config_file has this macro.
    if (size_t from = text.find("macro(check_required_components"), to = text.find("endmacro()", from);
        from != text.npos && to != text.npos)
      text.erase(from, to - from);
    // A package that reads components may load its targets only on request.
    if (!opt_.components.empty() || contains(text, "FIND_COMPONENTS") ||
        contains(text, "FIND_REQUIRED_"))
      return false;
    for (const auto& t : exported_targets(pkg.file.parent_path())) {
      if (handled_.count(t.name) || contains(text, t.file.filename().string())) continue;
      report_.unusable.push_back(t.name + " (package " + pkg.name + ")");
      broken_ = true;
      handled_.insert(t.name);
      report_.add({Level::Error, "targets-not-included", "find_package(" + pkg.name + ")",
                   "succeeds but defines no target. " + relative(ws_, t.file) + " defines " + t.name + ", and " +
                       pkg.file.filename().string() + " never includes it.",
                   {}});
      return true;
    }
    return false;
  }

  // The package does not load after the move. Finds out where it does load.
  // Returns false if it loads nowhere.
  bool retry_package(const PackageConfig& moved, const fs::path& rel, const Probe& failed, Probe& out,
                     Layout& works) {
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
    if (auto missing = packages_not_found(failed.run.output, moved.name); !missing.empty()) {
      for (const auto& m : missing) {
        std::string module = find_module_in_source(m);
        if (!module.empty())
          report_.add({Level::Error, "find-module-not-installed", subject,
                       "needs package " + m + ". The library finds it with its own " + module +
                           ", which was not installed.",
                       error_lines(ws_, failed.run)});
        else
          report_.add({Level::Unchecked, "dependency-not-here", subject,
                       "asks for package " + m + ", which CMake cannot find on this machine. Install it, or pass "
                       "its location after --.",
                       error_lines(ws_, failed.run, 4)});
      }
      return false;
    }
    if (opt_.components.empty() && contains(lower(text), "component")) {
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
    report_.add({Level::Error, "package-broken", subject, "fails while loading " + relative(ws_, moved.file) + ".",
                 error_lines(ws_, failed.run)});
    return false;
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

  void target_failed(const PackageConfig& moved, const fs::path& rel, const ProbedTarget& t, const TargetBuild& first,
                     bool hint, Layout from) {
    if (ws_.own_prefix()) {
      for (Layout l : {Layout::OldPrefix, Layout::AuthorTree}) {
        if (l <= from) continue;
        ws_.arrange(l);
        auto again = lab_.build(here(moved, rel), {t.name}, hint).front();
        if (!again.run.ok()) continue;
        depends_on_place("target " + t.name, l, first.run);
        accept(moved.name, t, again, l);
        return;
      }
      ws_.arrange(from);
    }
    report_.unusable.push_back(t.name + " (package " + moved.name + ")");
    broken_ = true;
    const std::string subject = "target " + t.name;
    const std::string text = one_line(first.run.output);
    if (auto missing = targets_not_found(first.run.output); !missing.empty()) {
      report_.add({Level::Error, "forgotten-dependency", subject,
                   "links to " + join(missing, ", ") + ", and the package config never finds it. A find_dependency() "
                   "call is probably missing.",
                   error_lines(ws_, first.run)});
    } else if (contains(text, "includes non-existent path")) {
      report_.add({Level::Error, "wrong-include-dir", subject, "names an include folder that was not installed.",
                   error_lines(ws_, first.run)});
    } else if (contains(text, "cannot find -l") || contains(text, "unable to find library -l")) {
      report_.add({Level::Error, "library-not-found", subject,
                   "links to a library by bare name, and the linker cannot find it.", error_lines(ws_, first.run)});
    } else {
      report_.add({Level::Error, "target-broken", subject, "an empty program that links to it does not build.",
                   error_lines(ws_, first.run)});
    }
  }

  void accept(const std::string& package, const ProbedTarget& t, const TargetBuild& b, Layout layout) {
    report_.usable.push_back(t.name + " (package " + package + ")");
    std::vector<std::string> machine;
    for (const auto* list : {&t.links, &t.include_dirs})
      for (const auto& x : *list)
        if (fs::path(x).is_absolute() && !is_inside(x, ws_.prefix()) && !is_inside(x, ws_.root())) machine.push_back(x);
    if (!machine.empty())
      report_.add({Level::Note, "machine-path", "target " + t.name,
                   "names a full path outside the package. It works only where the dependency is at the same place.",
                   machine});
    if (b.compile_command.empty()) return;
    auto command = compile_flags(b.compile_command);
    // The header checks run with the prefix moved.
    if (layout != Layout::Moved)
      for (auto& a : command) a = replace_all(a, ws_.original_prefix().string(), (ws_.root() / "moved").string());
    if (std::find(commands_.begin(), commands_.end(), command) == commands_.end()) commands_.push_back(command);
  }

  std::string find_module_in_source(const std::string& package) const {
    if (!ws_.own_prefix()) return {};
    const std::string file = "Find" + package + ".cmake";
    for (const auto& p : list_files(ws_.prefix()))
      if (p.filename() == file) return {};
    for (const auto& p : list_files(ws_.source_now()))
      if (p.filename() == file) {
        fs::path rel = p.lexically_relative(ws_.source_now());
        if (!third_party(rel)) return rel.generic_string();
      }
    return {};
  }

  void leftovers() {
    if (broken_ || !opt_.packages.empty()) return;
    std::vector<std::string> missed;
    for (const auto& name : names_)
      if (!handled_.count(name)) missed.push_back(name);
    if (!missed.empty())
      report_.add({Level::Unchecked, "targets-not-loaded", join(missed, ", "),
                   "defined in the installed files, but no find_package call here loaded " +
                       std::string(missed.size() == 1 ? "it" : "them") + ". Components may be needed.",
                   {}});
  }

  void headers() {
    if (interrupted()) return;
    if (commands_.empty()) {
      if (broken_)
        report_.add({Level::Unchecked, "headers", "installed headers", "no target was usable, so no header was tried. Run the check again after fixing that.", {}});
      return;
    }
    std::vector<fs::path> installed;
    if (fs::path inc = ws_.prefix() / "include"; fs::exists(inc)) installed = list_files(inc);
    bool reachable = variable_dirs_;
    for (const auto& c : commands_)
      for (const auto& d : include_dirs(c)) reachable = reachable || is_inside(d, ws_.prefix());
    if (!reachable) {
      if (installed.empty() || !ws_.own_prefix()) return;
      Finding f{broken_ ? Level::Unchecked : Level::Error, "headers-unreachable", relative(ws_, installed.front()),
                "", {}};
      f.message = "is installed, but no target gives consumers an include folder" +
                  std::string(broken_ ? ". Other targets failed, so this may be a side effect."
                                      : ". Linking to the library does not make its headers available.");
      report_.add(std::move(f));
      return;
    }
    // Targets with more include folders first, they make more headers work.
    std::stable_sort(commands_.begin(), commands_.end(), [](const auto& a, const auto& b) {
      return include_dirs(a).size() > include_dirs(b).size();
    });
    check_includes(ws_, commands_, report_);
    if (opt_.headers) check_headers_alone(ws_, commands_, report_);
  }

  const Options& opt_;
  Workspace& ws_;
  ConsumerLab lab_;
  Report report_;
  CompileCommands commands_;
  std::vector<std::string> names_;  // targets the installed files define
  std::set<std::string> handled_;
  bool variable_dirs_ = false;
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
  return {names.begin(), names.end()};
}

void check_leaked_paths(const Workspace& ws, Report& report) {
  if (!ws.own_prefix()) return;
  const std::pair<std::string, std::string> places[] = {{ws.source().string(), "source"},
                                                        {ws.build().string(), "build"}};
  for (const auto& p : list_files(ws.prefix())) {
    const std::string ext = lower(p.extension().string());
    const bool cmake = ext == ".cmake", pc = ext == ".pc";
    const bool header = ext == ".h" || ext == ".hh" || ext == ".hpp" || ext == ".hxx";
    if (!cmake && !pc && !header) continue;
    const std::string text = read_file(p);
    int number = 0;
    for (const auto& line : split_lines(text)) {
      ++number;
      const std::string t = trim(line);
      for (const auto& [path, what] : places) {
        if (!mentions_path(t, path)) continue;
        bool matters = false;
        if (cmake) matters = t[0] != '#';
        if (pc) matters = t[0] != '#' && (t.starts_with("Libs") || t.starts_with("Cflags") || contains(t.substr(0, t.find(path)), "="));
        if (header) matters = t.starts_with("#") && contains(t, "include");
        std::string shown = ws.pretty(t);
        if (shown.size() > 200) shown = shown.substr(0, 200) + "...";
        report.add({matters ? Level::Error : Level::Note, "leaked-path",
                    relative(ws, p) + (matters ? ":" + std::to_string(number) : ""),
                    "contains the path of the author's " + what + " folder.", {shown}});
        if (!matters) break;
      }
    }
  }
}

Report check(const Options& opt) {
  Workspace ws(opt);
  if (opt.prefix.empty()) ws.build_and_install();
  Report r = Checker(opt, ws).run();
  if (interrupted()) throw CheckStopped("interrupted");
  return r;
}
