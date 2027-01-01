// SPDX-License-Identifier: GPL-3.0-or-later
#include "pkgconfig.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "check.h"
#include "cmake_files.h"
#include "commands.h"
#include "compiler.h"
#include "consumer.h"
#include "header_files.h"
#include "includes.h"

namespace {

using Names = std::vector<std::string>;

constexpr size_t kMostHeaders = 25;
constexpr int kProgramTimeout = 60;
constexpr int kLinkTimeout = 300;
#ifdef _WIN32
constexpr const char* kBetweenPaths = ";";
#else
constexpr const char* kBetweenPaths = ":";
#endif

bool has(const Names& all, const std::string& one) { return std::find(all.begin(), all.end(), one) != all.end(); }

void add_new(Names& to, const std::string& one) {
  if (!has(to, one)) to.push_back(one);
}

Names operator+(Names a, const Names& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// Letters and digits only, so that toy-core, ToyCore and toy_core are the same.
std::string plain_letters(const std::string& name) {
  std::string out;
  for (const char c : lower(name))
    if (name_char(c) && c != '_') out += c;
  return out;
}

// toy for libtoy-1.2
std::string short_word(const std::string& name) {
  std::string out = plain_letters(name);
  if (out.size() > 4 && out.starts_with("lib")) out.erase(0, 3);
  while (out.size() > 2 && out.back() >= '0' && out.back() <= '9') out.pop_back();
  return out;
}

bool pc_name_char(char c) { return name_char(c) || c == '.'; }

// The names in ${...}.
Names variables_in(const std::string& value) {
  Names out;
  for (size_t at = 0; (at = value.find("${", at)) != value.npos;) {
    const size_t end = value.find('}', at);
    if (end == value.npos) break;
    if (at == 0 || value[at - 1] != '$') out.push_back(value.substr(at + 2, end - at - 2));
    at = end;
  }
  return out;
}

// Sets a variable of the environment for some time.
struct Environment {
  Environment(const char* n, const std::string& value) : name(n), old(get_env(n)) { set_env(n, value); }
  ~Environment() { set_env(name, old); }
  Environment(const Environment&) = delete;
  Environment& operator=(const Environment&) = delete;
  const char* name;
  std::string old;
};

bool version_known(const std::string& v) { return !v.empty() && v[0] >= '0' && v[0] <= '9'; }

// 1.2, 1.2.0 and 1.2.0-beta are the same.
std::string without_zeros(std::string v) {
  v = v.substr(0, v.find_first_not_of("0123456789."));
  while (v.ends_with(".0")) v.resize(v.size() - 2);
  return v;
}

bool static_file(const fs::path& p) {
  const std::string n = p.filename().generic_string();
  return n.ends_with(".a") && !n.ends_with(".dll.a");
}

// toy for libtoy.so.1, libtoy.a, libtoy.dll.a and toy.lib. Empty for other files.
std::string name_for_linker(const fs::path& p) {
  std::string n = library_name(p);
  for (std::string_view end : {".dll.a", ".a", ".so", ".dylib", ".tbd", ".lib"})
    if (n.ends_with(end)) {
      n.resize(n.size() - end.size());
      return n.starts_with("lib") && end != ".lib" ? n.substr(3) : n;
    }
  return {};
}

// The file that the linker takes for -lname, or an empty path.
fs::path library_file(const std::vector<std::string>& dirs, const std::string& name) {
  for (const auto& d : dirs)
    if (name.starts_with(":") && is_file(fs::path(d) / name.substr(1))) return fs::path(d) / name.substr(1);
  for (const auto& d : dirs)
    for (std::string_view end : {".so", ".dylib", ".tbd", ".dll.a", ".a"})
      if (const fs::path p = fs::path(d) / ("lib" + name + std::string(end)); is_file(p)) return p;
  return {};
}

// A symbol that only a C++ compiler makes.
bool symbol_of_cpp(const std::string& s) {
  return contains(s, "::") || contains(s, "(") || contains(s, "__cxa") || contains(s, "__gxx") || contains(s, "vtable") || contains(s, "typeinfo") ||
         s.starts_with("operator") || s.starts_with("_Z") || s.starts_with("std");
}

// The packages that pkg-config looked for in vain. pkgconf writes "Package 'b',
// required by 'toy', not found" and the older program "No package 'b' found".
Names modules_not_found(const std::string& output) {
  Names out;
  auto quoted = [](const std::string& l, size_t at) {
    const size_t start = l.find('\'', at), end = start == l.npos ? l.npos : l.find('\'', start + 1);
    return end == l.npos ? std::string() : l.substr(start + 1, end - start - 1);
  };
  for (const auto& l : split_lines(output)) {
    std::string name;
    if (l.starts_with("Package '") && l.ends_with("not found")) name = quoted(l, 0);
    if (const size_t at = l.find("No package '"); at != l.npos) name = quoted(l, at);
    if (!name.empty()) add_new(out, name.substr(0, name.find(' ')));
  }
  return out;
}

class PkgConfig {
 public:
  PkgConfig(const Options& opt, Workspace& ws) : opt_(opt), ws_(ws), lab_(opt, ws) {}

  Report run() {
    find_program();
    // Files for pkg-config usually have the full prefix in them. That is how they
    // are meant to be, so the library stays where it was installed.
    ws_.arrange(Workspace::Layout::OldPrefix);
    find_modules();
    const Environment path("PKG_CONFIG_PATH", search_path());
    const Environment no_uninstalled("PKG_CONFIG_DISABLE_UNINSTALLED", "1");
    const TargetBuild cpp = lab_.empty_program(false), c = lab_.empty_program(true);
    for (const auto& t : {cpp, c})
      if (!t.run.ok() || t.compile_command.empty()) throw CheckStopped("an empty program does not build with these settings, so no consumer can be tried" + ws_.pretty(reason(t.run)));
    cpp_ = compile_flags(cpp.compile_command);
    c_ = compile_flags(c.compile_command);
    if (msvc_style(cpp_)) throw CheckStopped("--pkg-config needs GCC or Clang. The flags in these files are written for them, and not for Visual Studio's compiler");
    linker_flags_ = split_flags(lab_.linker_flags());
    for (const auto& m : modules_)
      if (!interrupted()) module(m);
    if (ws_.own_prefix() && !opt_.allow_fixed_prefix && !interrupted()) moved();
    return std::move(report_);
  }

 private:
  struct Module {
    std::string name;
    fs::path file;  // below the prefix
    PcFile text;
  };

  std::string pretty(const std::string& s) const { return ws_.pretty(s); }
  std::string place(const Module& m) const { return "<prefix>/" + m.file.generic_string(); }

  void add(Level level, const char* kind, const std::string& subject, const std::string& message, Names evidence = {}) {
    for (auto& e : evidence) e = pretty(e);
    report_.add({level, kind, subject, message, std::move(evidence)});
  }

  void find_program() {
    if (!get_env("PKG_CONFIG_SYSROOT_DIR").empty()) throw CheckStopped("--pkg-config does not work with PKG_CONFIG_SYSROOT_DIR, which puts another folder before every path");
    // Hardly any library escapes the prefix in its file, and nobody installs there.
    if (const std::string p = ws_.original_prefix().generic_string(); p.find_first_of(" \t'\"#") != p.npos)
      throw CheckStopped("files for pkg-config rarely work in a folder such as " + p + ", because of a space or another special character in its path." + (ws_.own_prefix() ? " Set TMPDIR to another place" : ""));
    const std::string named = get_env("PKG_CONFIG");
    for (const std::string& p : named.empty() ? Names{"pkg-config", "pkgconf"} : Names{named}) {
      if (!::run({p, "--version"}, ws_.root(), kProgramTimeout).ok()) continue;
      program_ = p;
      return;
    }
    throw CheckStopped(named.empty() ? "there is no pkg-config on this machine" : "PKG_CONFIG names " + named + ", which does not start");
  }

  RunResult ask(const Names& args) const { return ::run(Names{program_} + args, ws_.root(), kProgramTimeout); }

  // lib/pkgconfig, lib/<machine>/pkgconfig and share/pkgconfig
  static bool searched(const fs::path& below_prefix) {
    Names parts;
    for (const auto& p : below_prefix) parts.push_back(p.generic_string());
    if (parts.size() < 3 || parts.size() > 4 || parts[parts.size() - 2] != "pkgconfig") return false;
    return parts[0].starts_with("lib") || (parts[0] == "share" && parts.size() == 3);
  }

  static bool wanted_name(const Names& packages, const std::string& name) {
    return packages.empty() || std::any_of(packages.begin(), packages.end(), [&](const auto& p) { return contains(plain_letters(name), plain_letters(p)); });
  }

  void find_modules() {
    std::vector<Module> elsewhere;
    for (const auto& p : list_files(ws_.prefix())) {
      const std::string name = p.stem().generic_string();
      if (p.extension() != ".pc" || name.ends_with("-uninstalled")) continue;
      Module m{name, p.lexically_relative(ws_.prefix()), parse_pc(read_file(p))};
      all_names_.insert(name);
      if (!wanted_name(opt_.packages, name)) continue;
      if (searched(m.file) && std::none_of(modules_.begin(), modules_.end(), [&](const auto& o) { return o.name == name; })) modules_.push_back(std::move(m));
      else if (!searched(m.file)) elsewhere.push_back(std::move(m));
    }
    for (const auto& m : elsewhere) {
      if (std::any_of(modules_.begin(), modules_.end(), [&](const auto& o) { return o.name == m.name; })) continue;
      report_.unusable.push_back(m.name + ".pc");
      // deps/lib/pkgconfig is the right place in a prefix of its own.
      const fs::path dir = m.file.parent_path();
      const std::string above = dir.parent_path().filename().generic_string();
      add(dir.filename() == "pkgconfig" && (above.starts_with("lib") || above == "share") ? Level::Note : Level::Error, "pc-wrong-folder", m.name + ".pc",
          "is installed as " + place(m) + ", and pkg-config does not look there. It looks in lib/pkgconfig and share/pkgconfig.");
    }
    if (!modules_.empty() || !elsewhere.empty()) return;
    std::string why = opt_.packages.empty() ? "the library installs no .pc file" : "there is no .pc file with the name " + join(opt_.packages, " or ") + " in it";
    if (const auto left = in_source(""); opt_.packages.empty() && !left.empty()) why += ". " + left + " was not installed";
    throw CheckStopped(why);
  }

  // The file in the source that name.pc is made of, or any if the name is empty.
  std::string in_source(const std::string& name) const {
    if (!ws_.own_prefix()) return {};
    for (const auto& p : list_files(ws_.source_now())) {
      std::string file = p.filename().generic_string();
      for (std::string_view end : {".in", ".cmake"})
        if (file.ends_with(end)) file.resize(file.size() - end.size());
      const fs::path rel = p.lexically_relative(ws_.source_now());
      if (file.ends_with(".pc") && (name.empty() || plain_letters(file) == plain_letters(name + ".pc")) && !third_party(rel))
        return "<source>/" + rel.generic_string();
    }
    return {};
  }

  // The folders of the library first, then those of its dependencies.
  std::string search_path() const {
    Names dirs;
    for (const auto& m : modules_) add_new(dirs, (ws_.prefix() / m.file).parent_path().generic_string());
    auto prefixes = [&](const std::string& value, char sep, const fs::path& base) {
      for (size_t start = 0; start <= value.size();) {
        const size_t end = std::min(value.find(sep, start), value.size());
        if (end > start) {
          fs::path p = value.substr(start, end - start);
          if (p.is_relative()) p = base / p;
          std::error_code ec;
          for (const char* lib : {"lib", "lib64", "share"})
            if (const fs::path d = p / lib / "pkgconfig"; fs::is_directory(d, ec)) add_new(dirs, d.lexically_normal().generic_string());
        }
        start = end + 1;
      }
    };
    const fs::path base = fs::absolute(opt_.source.empty() ? fs::path(".") : opt_.source);
    for (const auto& a : opt_.cmake_args)
      if (a.starts_with("-DCMAKE_PREFIX_PATH=") || a.starts_with("-DCMAKE_PREFIX_PATH:")) prefixes(a.substr(std::min(a.find('='), a.size() - 1) + 1), ';', base);
    prefixes(get_env("CMAKE_PREFIX_PATH"), kBetweenPaths[0], fs::current_path());
    if (const std::string users = get_env("PKG_CONFIG_PATH"); !users.empty()) dirs.push_back(users);
    return join(dirs, kBetweenPaths);
  }

  void broken(const Module& m) { report_.unusable.push_back(m.name + ".pc"); }

  void module(const Module& m) {
    step(opt_, "using " + m.name + ".pc");
    if (!text_is_filled(m)) return broken(m);
    // Older versions of pkg-config stop there, and pkgconf takes an empty text.
    Names undefined;
    const auto used = used_variables(m.text);
    for (const auto& u : m.text.undefined)
      if (used.count(u)) add_new(undefined, u);
    if (!undefined.empty()) {
      add(Level::Error, "pc-not-filled-in", m.name + ".pc", "uses ${" + join(undefined, "} and ${") + "}, and no line before that sets " + (undefined.size() == 1 ? "it." : "them."));
      return broken(m);
    }
    const auto plain = ask({"--print-errors", "--cflags", "--libs", m.name});
    if (!plain.ok()) return refused(m, plain);
    version(m);
    const PcFlags flags = read_pc_flags(plain.output);
    if (const std::string odd = unsafe_option(read_pc_flags(plain.output + "\n" + ask({"--static", "--cflags", "--libs", m.name}).output)); !odd.empty()) {
      broken(m);
      add(Level::Unchecked, "pc-odd-option", m.name + ".pc", "gives consumers the option " + odd + ", which can write files or start programs. It was not tried.");
      return;
    }
    const size_t before = report_.count(Level::Error);
    const bool dirs_there = folders(m, flags);
    headers(m, flags, dirs_there);
    const size_t unclear = report_.count(Level::Unchecked);
    link(m, flags);
    if (report_.count(Level::Error) > before) return broken(m);
    // Without every object of the library it may still work.
    if (report_.count(Level::Unchecked) > unclear && !link_program("c++", {}, flags).ok()) return broken(m);
    report_.usable.push_back(m.name + ".pc");
    working_.push_back(m.name);
  }

  // The variables that the fields need, also by way of others.
  static std::set<std::string> used_variables(const PcFile& f) {
    std::set<std::string> out;
    Names todo;
    for (const char* field : {"version", "requires", "requires.private", "libs", "libs.private", "cflags"})
      if (const auto at = f.fields.find(field); at != f.fields.end()) todo = todo + variables_in(at->second);
    while (!todo.empty()) {
      const std::string name = todo.back();
      todo.pop_back();
      if (!out.insert(name).second) continue;
      if (const auto at = f.variables.find(name); at != f.variables.end()) todo = todo + variables_in(at->second);
    }
    return out;
  }

  // False if a compiler or pkg-config could only stumble over the text.
  bool text_is_filled(const Module& m) {
    bool good = true;
    const auto used = used_variables(m.text);
    const bool only_shared = !installs_static();
    for (const auto& [field, value] : m.text.fields) {
      const std::string what = left_unfilled(field, value);
      if (what.empty()) continue;
      const bool matters = field == "version" || field == "requires" || field == "requires.private" || field == "libs" || field == "cflags" || (field == "libs.private" && !only_shared);
      std::string name = field;
      name[0] = static_cast<char>(name[0] - 'a' + 'A');
      add(matters ? Level::Error : Level::Note, "pc-not-filled-in", m.name + ".pc", "has " + what + " in " + name + ".", {name + ": " + value});
      good = good && !(matters && field != "version");
    }
    for (const auto& [name, value] : m.text.variables) {
      const std::string what = left_unfilled("", value);
      if (what.empty()) continue;
      const bool matters = used.count(name) > 0;
      add(matters ? Level::Error : Level::Note, "pc-not-filled-in", m.name + ".pc", "has " + what + " in the variable " + name + (matters ? "." : ", which none of its fields needs."), {name + "=" + value});
      good = good && !matters;
    }
    return good;
  }

  bool installs_static() const {
    for (const auto& p : list_files(ws_.prefix()))
      if (static_file(p)) return true;
    return false;
  }

  void refused(const Module& m, const RunResult& r) {
    broken(m);
    Names evidence;
    for (const auto& l : split_lines(r.output))
      if (!trim(l).empty() && evidence.size() < 6) evidence.push_back(l);
    const std::string subject = "pkg-config --cflags --libs " + m.name;
    const Names missing = modules_not_found(r.output);
    for (const auto& d : missing) {
      if (d == m.name) continue;
      std::string own;
      if (all_names_.count(d)) own = "That file is installed in a folder where pkg-config does not look.";
      else if (const std::string s = in_source(d); !s.empty()) own = s + " was not installed.";
      if (own.empty())
        for (const auto& l : split_lines(ask({"--list-all"}).output))
          if (const std::string name = l.substr(0, l.find(' ')); plain_letters(name) == plain_letters(d)) own = "There is a " + name + " here, and the name has to be the same.";
      if (own.empty())
        for (const auto& name : all_names_)
          if (name != m.name && short_word(name) == short_word(d)) own = "Yours is " + name + ".";
      if (own.empty()) continue;
      add(Level::Error, "pc-broken", subject, "asks for " + d + ". " + own, evidence);
      return;
    }
    if (!missing.empty() && !has(missing, m.name)) {
      add(Level::Unchecked, "dependency-not-here", subject, "asks for " + join(missing, ", ") + ", and pkg-config finds no such file on this machine.", evidence);
      return;
    }
    // A version of somebody else's package that is too old here says nothing.
    bool others = false;
    if (contains(r.output, "could not be satisfied") || contains(r.output, "Requested '")) {
      others = true;
      for (const auto& n : all_names_)
        if (contains(r.output, "'" + n + " ") && n != m.name) others = false;
    }
    if (others) add(Level::Unchecked, "dependency-not-here", subject, "asks for another version of a package than the one on this machine.", evidence);
    else add(Level::Error, "pc-broken", subject, "fails.", evidence);
  }

  void version(const Module& m) {
    std::string v;
    for (const auto& l : split_lines(ask({"--modversion", m.name}).output))
      if (!trim(l).empty() && !contains(trim(l), " ")) v = trim(l);  // and not a warning
    if (const auto at = m.text.fields.find("version"); at == m.text.fields.end() || trim(at->second).empty()) {
      add(Level::Error, "pc-version", m.name + ".pc", "has no version, so a consumer that asks for \"" + m.name + " >= 1.0\" does not get it.");
      return;
    }
    // pkg-config compares letters with numbers as rpm does, and a letter is older.
    if (!ask({"--atleast-version=0", m.name}).ok()) {
      add(Level::Error, "pc-version", m.name + ".pc", "says version " + v + ", and for pkg-config that is lower than 0. A consumer that asks for \"" + m.name + " >= 1.0\" does not get it.");
      return;
    }
    if (!ws_.own_prefix()) return;
    const std::string project = cache_value(ws_.build_now(), "CMAKE_PROJECT_VERSION");
    if (version_known(v) && version_known(project) && without_zeros(v) != without_zeros(project))
      add(Level::Note, "pc-version", m.name + ".pc", "says version " + v + ", and project() in the CMakeLists.txt says " + project + ".");
  }

  // Looks at the folders behind -I and -L. False if one for headers is not there.
  bool folders(const Module& m, const PcFlags& flags) {
    bool headers = true;
    for (const auto* dirs : {&flags.include_dirs, &flags.library_dirs})
      for (const auto& d : *dirs) {
        std::error_code ec;
        if (fs::path(d).is_absolute() && fs::is_directory(d, ec)) continue;
        const bool include = dirs == &flags.include_dirs;
        if (include) headers = false;
        missing_dirs_[m.name].push_back((include ? "-I" : "-L") + d);
      }
    return headers;
  }

  Names missing_dirs(const Module& m, std::string_view start) const {
    Names out;
    if (const auto at = missing_dirs_.find(m.name); at != missing_dirs_.end())
      for (const auto& d : at->second)
        if (d.starts_with(start)) add_new(out, d);
    return out;
  }

  // The headers below some folders that consumers are meant to include.
  std::vector<fs::path> headers_in(const std::vector<fs::path>& dirs, const Module& m) const {
    std::vector<std::pair<std::ptrdiff_t, fs::path>> found;
    std::set<fs::path> seen;
    for (const auto& dir : dirs)
      for (const auto& p : list_files(dir)) {
        const fs::path rel = p.lexically_relative(dir);
        if (!main_header(p) || private_header(rel) || third_party(rel) || !seen.insert(p).second) continue;
        // In a prefix that packages share it can belong to another one.
        if (!ws_.own_prefix() && !contains(plain_letters(rel.generic_string()), short_word(m.name))) continue;
        found.emplace_back(std::distance(rel.begin(), rel.end()), p);
      }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<fs::path> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
  }

  // Flags of somebody for whom the library works: a CMake target with the same
  // library file, or the author's own build.
  struct Other {
    std::string name;       // of the target, empty for the author's build
    Names flags;            // for the compiler
    PackageConfig package;  // of the target
    Names whole;            // its static library, to link all of it
    Names links;            // what it links to
  };

  void find_targets() {
    if (looked_for_targets_) return;
    looked_for_targets_ = true;
    for (const auto& pkg : package_configs(ws_.prefix())) {
      Names names;
      for (const auto& t : exported_targets(ws_.prefix())) names.push_back(t.name);
      const Probe p = lab_.probe(pkg, names, false);
      if (!p.found) continue;
      for (const auto& t : p.targets)
        if (t.type != "EXECUTABLE" && t.type != "MODULE_LIBRARY") targets_.emplace_back(pkg, t);
    }
  }

  std::optional<Other> target_for(const Module& m, const std::vector<fs::path>& own) {
    if (const auto at = others_.find(m.name); at != others_.end()) return at->second;
    std::optional<Other> out;
    find_targets();
    std::set<std::string> files;
    for (const auto& f : own) files.insert(library_name(f));
    const ProbedTarget* found = nullptr;
    const PackageConfig* package = nullptr;
    for (const auto& [pkg, t] : targets_) {
      const std::string last = t.name.substr(t.name.rfind(':') == t.name.npos ? 0 : t.name.rfind(':') + 1);
      const bool same = files.empty() ? t.files.empty() && (targets_.size() == 1 || plain_letters(last) == plain_letters(m.name))
                                      : std::any_of(t.files.begin(), t.files.end(), [&](const auto& f) { return files.count(library_name(f)); });
      if (!same || found) continue;
      found = &t;
      package = &pkg;
    }
    if (found) {
      step(opt_, "building a consumer for " + found->name + " to compare");
      const auto b = lab_.build(*package, {found->name}, false).front();
      if (b.run.ok() && !b.compile_command.empty()) out = Other{found->name, compile_flags(b.compile_command), *package, found->type == "STATIC_LIBRARY" ? Names{found->name} : Names(), found->links};
    }
    others_[m.name] = out;
    return out;
  }

  // What the author's build has and consumers may need: macros, the standard and
  // folders outside of the source and the build.
  std::vector<Names> author_flags(const std::string& lang) const {
    std::vector<Names> out;
    if (!ws_.own_prefix()) return out;
    const auto sources = library_sources(ws_);
    for (const auto& command : author_commands(ws_)) {
      if (command.empty() || (fs::path(command.back()).extension() == ".c") != (lang == "c")) continue;
      if (!sources.empty() && !sources.count(fs::path(command.back()).lexically_normal())) continue;
      Names some;
      for (const auto& f : compile_flags(command))
        if (f.starts_with("-D") || f.starts_with("-std=")) some.push_back(f);
      for (const auto& d : include_dirs(command))
        if (!is_inside(d, ws_.root())) some.push_back("-I" + d.generic_string());
      if (std::find(out.begin(), out.end(), some) == out.end()) out.push_back(some);
      if (out.size() == 4) break;
    }
    return out;
  }

  static std::string standard_in(const Names& flags) {
    std::string out;
    for (const auto& f : flags)
      if (f.starts_with("-std=")) out = f;
    return out;
  }

  Names compiler_flags(const PcFlags& flags) const {
    Names out;
    for (size_t i = 0; i < flags.all.size(); ++i) {
      const std::string& f = flags.all[i];
      if (f.starts_with("-l") || f.starts_with("-L") || f.starts_with("-Wl,") || !f.starts_with("-")) continue;
      if (f == "-framework") {
        ++i;
        continue;
      }
      out.push_back(f);
      if ((f == "-I" || f == "-D" || f == "-isystem" || f == "-idirafter" || f == "-include") && i + 1 < flags.all.size()) out.push_back(flags.all[++i]);
    }
    return out;
  }

  void headers(const Module& m, const PcFlags& flags, bool dirs_there) {
    const Compiler compiler{ws_};
    std::vector<fs::path> dirs;
    auto take = [&](const fs::path& d) {
      std::error_code ec;
      if (ws_.in_prefix(d) && fs::is_directory(d, ec)) dirs.push_back(d);
    };
    for (const auto& d : flags.include_dirs) take(fs::path(d).lexically_normal());
    if (!ws_.own_prefix())
      for (const auto& d : compiler.system_dirs(cpp_)) take(d);
    const auto reached = headers_in(dirs, m);
    if (reached.empty()) {
      unreachable(m, flags, dirs_there);
      return;
    }
    if (const Names gone = missing_dirs(m, "-I"); !gone.empty())
      add(Level::Note, "pc-wrong-path", m.name + ".pc", "names a folder for headers that is not there. The headers are found by another one.", gone);

    const Names own = compiler_flags(flags);
    std::map<std::string, std::pair<Names, Names>> failed;  // by the cause: the headers, and the first message
    Names newer;
    size_t tried = 0, bad = 0;
    RunResult first;
    for (const auto& h : reached) {
      if (tried == kMostHeaders || interrupted()) break;
      ++tried;
      bool any = false, counted = false;
      for (const char* lang : {"c++", "c"}) {
        const bool in_c = std::string_view(lang) == "c";
        if (in_c && !header_for_c(ws_, h)) continue;
        const Names base = in_c ? c_ : cpp_;
        const auto r = compiler.compile(base + own, h, lang);
        if (r.ok()) {
          any = true;
          continue;
        }
        if (first.output.empty()) first = r;
        const auto [cause, standard] = why(m, flags, base, own, h, lang);
        if (cause.empty()) {
          if (!standard.empty()) newer.push_back(standard);
          continue;
        }
        if (!std::exchange(counted, true)) {
          auto& [names, message] = failed[cause];
          names.push_back(short_name(h, dirs));
          if (message.empty()) message = error_lines(ws_, r, 4);
        }
        break;
      }
      if (!any) ++bad;
    }
    for (const auto& [cause, what] : failed) {
      const auto& names = what.first;
      add(Level::Error, "pc-header", "#include <" + names[0] + ">" + (names.size() > 1 ? " and " + std::to_string(names.size() - 1) + " more" : ""),
          "does not compile with the flags from " + m.name + ".pc. " + cause, what.second);
    }
    if (failed.empty() && !newer.empty())
      add(Level::Note, "needs-author-flags", m.name + ".pc", "has headers that need " + newer.front() + ". There is no usual way to say that in a file for pkg-config, so the README has to.");
    if (failed.empty() && newer.empty() && tried && bad == tried)
      add(Level::Unchecked, "headers", m.name + ".pc", "none of its headers compiles alone, and not with other flags of this library either.", error_lines(ws_, first, 4));
  }

  static std::string short_name(const fs::path& h, const std::vector<fs::path>& dirs) {
    std::string best;
    for (const auto& d : dirs)
      if (is_inside(h, d))
        if (const std::string rel = h.lexically_relative(d).generic_string(); rel.size() > best.size()) best = rel;
    return best;
  }

  // Why a header fails with the flags of pkg-config and works for others. The
  // second text is the standard that it needs, if that is all.
  std::pair<std::string, std::string> why(const Module& m, const PcFlags& flags, const Names& base, const Names& own, const fs::path& h, const char* lang) {
    const Compiler compiler{ws_};
    const bool in_c = std::string_view(lang) == "c";
    std::vector<std::pair<std::string, Names>> others;
    if (const auto t = target_for(m, own_libraries(flags)); t && !t->flags.empty()) others.emplace_back("With the CMake target " + t->name + " it does", t->flags);
    // With several files nobody can tell which of them a header belongs to.
    if (others.empty() && modules_.size() == 1) {
      // <toy/part.h> in a header, and only the folder include/toy.
      Names above;
      for (const auto& i : flags.include_dirs)
        for (fs::path d = fs::path(i).lexically_normal().parent_path(); d != ws_.prefix() && ws_.in_prefix(d); d = d.parent_path()) add_new(above, "-I" + d.generic_string());
      if (!above.empty()) others.emplace_back("It does", own + above);
      for (const auto& a : author_flags(lang)) others.emplace_back("In your own build it does", own + a);
    }
    for (const auto& [who, more] : others) {
      Names some;  // that pkg-config does not give
      for (const auto& f : more)
        if (!has(base, f) && !has(own, f)) add_new(some, f);
      if (in_c) std::erase_if(some, [](const auto& f) { return f.starts_with("-std=") && contains(f, "++"); });
      const bool from_target = who.starts_with("With");
      const Names full = from_target && !in_c ? more : base + own + some;
      if (!compiler.compile(full, h, lang).ok()) continue;
      const std::string standard = standard_in(some);
      if (!standard.empty() && compiler.compile(base + own + Names{standard}, h, lang).ok()) return {"", standard};
      const Names basis = standard.empty() ? base + own : base + own + Names{standard};
      Names macros, folders;
      for (const auto& f : some)
        if (f.starts_with("-D")) macros.push_back(f);
      for (const auto& d : include_dirs(more + Names{"x.cpp"}))
        if (std::none_of(flags.include_dirs.begin(), flags.include_dirs.end(), [&](const auto& i) { return fs::path(i).lexically_normal() == d.lexically_normal(); })) folders.push_back("-I" + d.generic_string());
      for (const auto& f : macros)
        if (compiler.compile(basis + Names{f}, h, lang).ok()) return {who + ", with " + f + ". Cflags lacks that.", ""};
      for (const auto& f : folders)
        if (compiler.compile(basis + Names{f}, h, lang).ok()) return {who + ", with " + pretty(f) + ". " + (ws_.in_prefix(f.substr(2)) ? "Cflags lacks that." : "Requires or Cflags lacks what gives that."), ""};
      return {who + ".", ""};
    }
    return {};
  }

  void unreachable(const Module& m, const PcFlags& flags, bool dirs_there) {
    const auto all = headers_in({ws_.prefix()}, m);
    if (all.empty()) {
      if (ws_.own_prefix() || flags.libraries.empty()) return;
      // Nobody can tell whose headers the others in this prefix are.
      if (!dirs_there) add(Level::Note, "pc-wrong-path", m.name + ".pc", "names a folder for headers that is not there.", missing_dirs(m, "-I"));
      add(Level::Unchecked, "headers", m.name + ".pc", "no installed header has its name in the path, so none was tried.");
      return;
    }
    const bool certain = modules_.size() == 1 && ws_.own_prefix();
    if (!dirs_there) {
      add(Level::Error, "pc-wrong-path", m.name + ".pc", "names a folder for headers that is not there. No header of the library is found.", missing_dirs(m, "-I"));
      return;
    }
    // One that only names others, or only has variables.
    if (!certain && flags.libraries.empty()) return;
    if (!ws_.own_prefix()) {
      add(Level::Unchecked, "headers", m.name + ".pc", "no header in the folders that it names has its name, so none was tried.");
      return;
    }
    add(certain ? Level::Error : Level::Note, "pc-header", m.name + ".pc",
        std::string(flags.include_dirs.empty() ? "gives no folder for headers" : "gives only folders without headers of this library") + ", so consumers find " +
            (all.size() == 1 ? "the header" : "none of the " + std::to_string(all.size()) + " headers") + " only if the library is installed where every compiler looks.",
        {pretty(all.front().generic_string())});
  }

  // The files in the prefix that the flags name, in that order.
  std::vector<fs::path> own_libraries(const PcFlags& flags) const {
    std::vector<fs::path> out;
    auto take = [&](const fs::path& p) {
      if (!p.empty() && ws_.in_prefix(p) && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    };
    for (const auto& l : flags.libraries) take(library_file(flags.library_dirs, l));
    for (const auto& f : flags.all)
      if (!f.starts_with("-") && is_file(f) && !name_for_linker(f).empty()) take(f);
    return out;
  }

  RunResult link_program(const std::string& lang, const Names& before, const PcFlags& flags, const Names& after = {}) {
    const bool in_c = lang == "c";
    const fs::path dir = ws_.root() / "pkg-config", source = dir / (in_c ? "main.c" : "main.cpp");
    if (!fs::exists(source)) write_file(source, in_c ? "int main(void) { return 0; }\n" : "int main() { return 0; }\n");
    Names args = (in_c ? c_ : cpp_) + compiler_flags(flags) + Names{source.generic_string(), "-o", (dir / "program").generic_string()} + linker_flags_;
#if !defined(_WIN32) && !defined(__APPLE__)
    // Some systems set this for every program. Without it, a shared library that
    // this empty program does not need could stop the link.
    args.push_back("-Wl,--as-needed");
#endif
    args = args + before;
    const Names compile = compiler_flags(flags);
    size_t c = 0;
    for (const auto& f : flags.all) {  // what is left is for the linker
      if (c < compile.size() && compile[c] == f) ++c;
      else args.push_back(f);
    }
    return ::run(args + after, dir, kLinkTimeout);
  }

  // Every object of the files, needed or not.
  static Names whole(const std::vector<fs::path>& files) {
    Names out;
    if (files.empty()) return out;
#ifdef __APPLE__
    for (const auto& f : files) out.push_back("-Wl,-force_load," + f.generic_string());
#else
    out.push_back("-Wl,--whole-archive");
    for (const auto& f : files) out.push_back(f.generic_string());
    out.push_back("-Wl,--no-whole-archive");
#endif
    return out;
  }

  static bool twice(const RunResult& r) { return contains(r.output, "multiple definition") || contains(r.output, "duplicate symbol"); }

  void link(const Module& m, const PcFlags& flags) {
    if (interrupted() || !names_are_right(m, flags)) return;
    const auto own = own_libraries(flags);
    std::vector<fs::path> archives;
    for (const auto& p : own)
      if (static_file(p)) archives.push_back(p);
    const auto with_static = ask({"--static", "--cflags", "--libs", m.name});
    const PcFlags more = with_static.ok() ? read_pc_flags(with_static.output) : flags;
    if (!archives.empty() && more.all != flags.all && !names_are_right(m, more)) return;
    Names all = whole(archives);
    auto r = link_program("c++", all, flags);
    if (twice(r)) {  // two libraries with the same function are meant for either one
      all.clear();
      r = link_program("c++", all, flags);
    }
    if (r.ok()) {
      if (archives.empty()) return;
      if (more.all != flags.all)
        if (const auto s = link_program("c++", {}, more); !s.ok() && !missing_libraries(s.output).empty()) return library_missing(m, more, s);
      if (!all.empty()) program_in_c(m, flags, more, all);
      return;
    }
    if (!missing_libraries(r.output).empty()) return library_missing(m, flags, r);
    if (more.all != flags.all) {
      const auto s = link_program("c++", all, more);
      if (s.ok()) return needs_static(m, archives, r);
      if (!missing_libraries(s.output).empty()) return library_missing(m, more, s);
      r = s;
    }
    undefined(m, more, all, r, "c++");
  }

  void needs_static(const Module& m, const std::vector<fs::path>& archives, const RunResult& r) {
    Names symbols = undefined_symbols(r.output);
    if (symbols.size() > 4) symbols.resize(4);
    if (archives.empty()) return add(Level::Unchecked, "pc-undefined-symbols", m.name + ".pc", "links only with pkg-config --static, although no static library is installed.", error_lines(ws_, r, 4));
    add(Level::Note, "pc-needs-static", m.name + ".pc", "is installed with a static library only, and works only with pkg-config --static. Consumers who leave that out get undefined symbols. "
        "What the static library needs could be in Requires and Libs if there is no shared one.", symbols);
  }

  // Looks at -l and -L without a linker. False if there is nothing left to try.
  bool names_are_right(const Module& m, const PcFlags& flags) {
    const Names gone = missing_dirs(m, "-L");
    std::map<std::string, fs::path> there;  // the libraries in the prefix
    for (const auto& p : list_files(ws_.prefix()))
      if (const std::string n = name_for_linker(p); !n.empty()) there.emplace(n, p);
    if (!ws_.own_prefix()) {  // the linker may look there anyway
      if (flags.libraries.empty() && own_libraries(flags).empty())
        for (const auto& [name, file] : there)
          if (plain_letters(name) == short_word(m.name) && (file.parent_path().parent_path() == ws_.prefix() || file.parent_path() / "pkgconfig" == (ws_.prefix() / m.file).parent_path()))
            add(Level::Note, "pc-library-not-found", m.name + ".pc", "does not name a library, although one with its name is installed. Consumers who need it lack -l" + name + ".", {pretty(file.generic_string())});
      return true;
    }
    for (const auto& l : flags.libraries) {
      if (!library_file(flags.library_dirs, l).empty()) continue;
      if (const auto at = there.find(l); at != there.end()) {
        const std::string dir = pretty(at->second.parent_path().generic_string());
        if (gone.empty()) add(Level::Error, "pc-library-not-found", "-l" + l, "is in " + dir + ", and " + m.name + ".pc gives no -L for that folder.");
        else add(Level::Error, "pc-wrong-path", m.name + ".pc", "names a folder for libraries that is not there. The library is in " + dir + ".", gone);
        return false;
      }
      if (link_program("c++", {}, only_library(flags, l)).ok()) continue;  // somebody else's
      // toyd, toy-1 and libtoy for toy
      for (const auto& [name, file] : there) {
        const std::string a = plain_letters(name), b = plain_letters(l);
        if (b.size() < 2 || !(a == b || a == b + "d" || a == b + "s" || a == b + "static" || "lib" + a == b || a == "lib" + b || a + "d" == b || a + "static" == b || only_digits_after(a, b) || only_digits_after(b, a))) continue;
        add(Level::Error, "pc-library-not-found", "-l" + l, "is in " + m.name + ".pc, and the installed file is " + pretty(file.generic_string()) + ".");
        return false;
      }
      for (const auto& p : list_files(ws_.build_now()))
        if (name_for_linker(p) == l) {
          add(Level::Error, "pc-library-not-found", "-l" + l, "is in " + m.name + ".pc. Your build makes that library, and it was not installed.", {pretty(p.generic_string())});
          return false;
        }
    }
    if (!gone.empty() && !flags.libraries.empty())
      add(Level::Note, "pc-wrong-path", m.name + ".pc", "names a folder for libraries that is not there. Its libraries are found without it.", gone);
    // A plugin is in a folder of its own.
    const fs::path dir = there.empty() ? fs::path() : there.begin()->second.parent_path();
    if (own_libraries(flags).empty() && modules_.size() == 1 && there.size() == 1 && contains(plain_letters(m.name), plain_letters(there.begin()->first)) &&
        (dir.parent_path() == ws_.prefix() || dir / "pkgconfig" == (ws_.prefix() / m.file).parent_path()))
      add(Level::Error, "pc-library-not-found", m.name + ".pc", "does not name the installed library. Consumers need -l" + there.begin()->first + " in Libs.", {pretty(there.begin()->second.generic_string())});
    return true;
  }

  static PcFlags only_library(const PcFlags& flags, const std::string& name) {
    PcFlags out;
    for (const auto& d : flags.library_dirs) out.all.push_back("-L" + d);
    out.all.push_back("-l" + name);
    return out;
  }

  static bool only_digits_after(const std::string& longer, const std::string& shorter) {
    return longer.size() > shorter.size() && longer.starts_with(shorter) && longer.find_first_not_of("0123456789", shorter.size()) == longer.npos;
  }

  // The linker does not find a library that is nowhere in the prefix or the build.
  void library_missing(const Module& m, const PcFlags& flags, const RunResult& r) {
    const Names missing = missing_libraries(r.output);
    const std::string names = join(missing, ", ");
    if (const auto t = target_for(m, own_libraries(flags)))
      return add(Level::Error, "pc-library-not-found", names, "is not found with the flags from " + m.name + ".pc. A program that links to the CMake target " + t->name + " builds here.", error_lines(ws_, r, 4));
    // Another name for the library of this package.
    if (!ws_.own_prefix() && own_libraries(flags).empty())
      for (const auto& p : list_files(ws_.prefix()))
        if (const std::string n = name_for_linker(p); !n.empty() && plain_letters(n) == short_word(m.name))
          return add(Level::Error, "pc-library-not-found", names, "is in " + m.name + ".pc and is not found, and the installed file is " + pretty(p.generic_string()) + ".", error_lines(ws_, r, 4));
    // The author's build has found it by a full path.
    for (const auto& f : author_libraries())
      for (const auto& l : missing)
        if ("-l" + name_for_linker(f) == l)
          return add(Level::Error, "pc-library-not-found", l, "is not found with the flags from " + m.name + ".pc. Your own build links to " + f + ". Requires or -L could lead there.", error_lines(ws_, r, 4));
    add(Level::Unchecked, "dependency-not-here", names, "is in " + m.name + ".pc, and the linker does not find it on this machine.", error_lines(ws_, r, 4));
  }

  // Libraries from outside that the author's own programs and libraries link to.
  Names author_libraries() const {
    Names out;
    if (!ws_.own_prefix()) return out;
    for (const auto& f : link_fragments(ws_)) {
      if (f.starts_with("-l") || f == "-pthread") add_new(out, f);
      else if (is_file(f) && !is_inside(f, ws_.root()) && !name_for_linker(f).empty()) add_new(out, f);
    }
    return out;
  }

  void undefined(const Module& m, const PcFlags& flags, const Names& all, const RunResult& r, const std::string& lang) {
    Names symbols = undefined_symbols(r.output);
    const std::string who = lang == "c" ? "A C program that uses " : "A program that uses ";
    const Names evidence = error_lines(ws_, r, 4);
    const std::string what = symbols.empty() ? "does not link" : "lacks " + symbols[0] + (symbols.size() > 1 ? " and " + std::to_string(symbols.size() - 1) + " more" : "");
    // One library that would help is the best explanation.
    Names help;
    for (const char* l : {"-lm", "-pthread", "-ldl", "-lrt"}) help.push_back(l);
    const auto own = own_libraries(flags);
    for (const auto& p : list_files(ws_.prefix()))
      if (ws_.own_prefix() && !name_for_linker(p).empty() && std::find(own.begin(), own.end(), p) == own.end() && help.size() < 30) add_new(help, p.generic_string());
    for (const auto& l : author_libraries()) {
      if (!l.starts_with("-")) add_new(help, "-l" + name_for_linker(l));  // works without the folder, if the system has it
      add_new(help, l);
    }
    for (const auto& l : help)
      if (!interrupted() && link_program(lang, all, flags, {l}).ok())
        return add(Level::Error, "pc-undefined-symbols", m.name + ".pc", who + "it " + what + ", also with --static. " + pretty(l) + " would give that.", evidence);
    if (help.size() > 1 && !interrupted() && link_program(lang, all, flags, help).ok())
      return add(Level::Error, "pc-undefined-symbols", m.name + ".pc", who + "it " + what + ", also with --static. Your own build links to more libraries than this file names.", evidence);
    if (const auto t = target_for(m, own_libraries(flags)); t && lang != "c" && lab_.build(t->package, {t->name}, false, {t->whole}).front().run.ok())
      return add(Level::Error, "pc-undefined-symbols", m.name + ".pc", who + "it " + what + ", also with --static. With the CMake target " + t->name + " it builds" + (t->links.empty() ? "." : ", and that links to " + join(t->links, ", ") + "."), evidence);
    add(Level::Unchecked, "pc-undefined-symbols", m.name + ".pc", who + "it " + what + ", and nothing here shows where that should come from.", evidence);
  }

  // A C++ compiler adds libm and more by itself. A C compiler does not.
  void program_in_c(const Module& m, const PcFlags& flags, const PcFlags& more, const Names& all) {
    if (ws_.own_prefix())
      for (const auto& s : library_sources(ws_))
        if (const auto e = lower(s.extension().generic_string()); e == ".cpp" || e == ".cc" || e == ".cxx" || e == ".mm" || e == ".ixx" || e == ".cppm") return;
    auto r = link_program("c", all, flags);
    auto cpp = [](const RunResult& x) {
      const Names s = undefined_symbols(x.output);
      return s.empty() || std::any_of(s.begin(), s.end(), symbol_of_cpp);
    };
    if (r.ok() || cpp(r)) return;
    if (more.all != flags.all) {
      const auto s = link_program("c", all, more);
      if (s.ok()) return needs_static(m, {ws_.prefix()}, r);
      if (cpp(s)) return;
      r = s;
    }
    undefined(m, more, all, r, "c");
  }

  // Package managers and Windows move the files. pkg-config can follow that if
  // everything hangs on the variable prefix.
  void moved() {
    if (working_.empty()) return;
    ws_.arrange(Workspace::Layout::Moved);
    const Environment path("PKG_CONFIG_PATH", search_path());
    for (const auto& m : modules_) {
      if (!has(working_, m.name)) continue;
      const auto r = ask({"--define-prefix", "--static", "--cflags", "--libs", m.name});
      if (!r.ok()) continue;
      Names old;
      const std::string gone = ws_.original_prefix().generic_string();
      for (const auto& f : read_pc_flags(r.output).all)
        if (contains(f, gone + "/") || f.ends_with(gone)) add_new(old, f);
      if (!old.empty())
        add(Level::Note, "pc-fixed-prefix", m.name + ".pc", "still gives the old folder after the library was moved, also with pkg-config --define-prefix. What starts with ${prefix} is changed by every version of it.", old);
    }
    ws_.arrange(Workspace::Layout::OldPrefix);
  }

  const Options& opt_;
  Workspace& ws_;
  ConsumerLab lab_;
  Report report_;
  std::string program_;
  std::vector<Module> modules_;
  std::set<std::string> all_names_;  // of all files, also those that pkg-config does not find
  Names working_;                    // modules without a finding
  Names cpp_, c_, linker_flags_;     // compiler and options of a consumer
  std::map<std::string, Names> missing_dirs_;
  bool looked_for_targets_ = false;
  std::vector<std::pair<PackageConfig, ProbedTarget>> targets_;
  std::map<std::string, std::optional<Other>> others_;
};

}  // namespace

PcFile parse_pc(std::string_view text) {
  PcFile out;
  std::string whole;  // one line of the file, with those that go on
  auto line = [&](std::string l) {
    for (size_t at = 0; (at = l.find('#', at)) != l.npos; ++at)
      if (at == 0 || l[at - 1] != '\\') {
        l.resize(at);
        break;
      }
    size_t end = 0;
    l = trim(l);
    while (end < l.size() && pc_name_char(l[end])) ++end;
    size_t sign = end;
    while (sign < l.size() && (l[sign] == ' ' || l[sign] == '\t')) ++sign;
    if (!end || sign == l.size() || (l[sign] != '=' && l[sign] != ':')) return;
    const std::string name = l.substr(0, end), value = trim(l.substr(sign + 1));
    for (const auto& v : variables_in(value))
      if (v != "pcfiledir" && v != "pc_sysrootdir" && v != "pc_top_builddir" && !out.variables.count(v)) add_new(out.undefined, v);
    if (l[sign] == '=') out.variables[name] = value;
    else out.fields[lower(name)] = value;
  };
  for (std::string l : split_lines(text)) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (!l.empty() && l.back() == '\\') {
      l.back() = ' ';
      whole += l;
      continue;
    }
    line(whole + l);
    whole.clear();
  }
  line(whole);
  return out;
}

PcFlags read_pc_flags(const std::string& output) {
  PcFlags out;
  // Warnings of pkg-config are between the flags, on lines of their own.
  std::string one;
  for (const auto& l : split_lines(output)) {
    const std::string first = l.substr(0, l.find_first_of(" \r"));
    if (first.starts_with("-") || first.starts_with("@") || (fs::path(first).is_absolute() && !first.ends_with(":"))) one += l + " ";
  }
  out.all = shell_split(one);
  for (size_t i = 0; i < out.all.size(); ++i) {
    const std::string& f = out.all[i];
    auto value = [&](size_t size) { return f.size() > size ? f.substr(size) : i + 1 < out.all.size() ? out.all[i + 1] : std::string(); };
    std::vector<std::string>* to = nullptr;
    std::string v;
    if (f == "-isystem" || f == "-idirafter") to = &out.include_dirs, v = value(f.size());
    else if (f.starts_with("-I")) to = &out.include_dirs, v = value(2);
    else if (f.starts_with("-L")) to = &out.library_dirs, v = value(2);
    else if (f.starts_with("-l")) to = &out.libraries, v = value(2);
    if (!to) continue;
    if (!v.empty()) to->push_back(v);
    if (f == "-isystem" || f == "-idirafter" || f.size() == 2) ++i;
  }
  return out;
}

std::string unsafe_option(const PcFlags& flags) {
  for (const auto& f : flags.all) {
    for (std::string_view start : {"-o", "-B", "-M", "-save-temps", "--save-temps", "-dump", "-aux-info", "-fdump", "-fplugin", "-fpass-plugin", "-wrapper", "-specs", "--specs",
                                   "-fprofile", "-fmodules-cache", "-fmodule-output", "-fcrash", "-Xclang", "-load", "-ld-path", "--ld-path", "-fuse-ld=/", "-T", "--output", "--config", "-fsave", "-ftime-trace", "-foptimization-record", "-cc1", "-Xassembler", "-Wa,", "-ccc", "-fopt-info", "-fcallgraph", "-serialize-diagnostics", "--serialize-diagnostics", "-MJ", "-index-store", "@",
                                   "-Wp,-M", "-Xpreprocessor", "-fdiagnostics-add-output", "-fdiagnostics-set-output", "-fproc-stat-report"})
      if (f.starts_with(start)) return f;
    // For the linker, after -Wl, or as a word of its own behind -Xlinker.
    if (f == "-Xlinker") return f;
    if (!f.starts_with("-Wl,")) continue;
    std::string part;
    for (const char c : f.substr(4) + ",") {
      if (c != ',') {
        part += c;
        continue;
      }
      const std::string word = part.substr(std::min(part.find_first_not_of('-'), part.size()));
      for (std::string_view start : {"Map", "map", "o=", "output", "out-implib", "output-def", "dependency", "dependency_info", "plugin", "load", "T", "script", "reproduce", "lto_library", "object_path_lto", "cache_path_lto", "thinlto-cache", "save-temps", "print-map", "trace-file", "order_file", "write",
                                     "error-handling-script", "time-trace", "pdb", "repro", "why-extract", "print-symbol-order", "opt-remarks"})
        if (part.starts_with("-") && word.starts_with(start)) return f;
      if (part == "-o" || (part.starts_with("-o") && !part.starts_with("-order") && !part.starts_with("-oformat") && !part.starts_with("-objc") && !part.starts_with("-ObjC"))) return f;
      if (part.starts_with("@")) return f;
      part.clear();
    }
  }
  return {};
}

std::string left_unfilled(const std::string& field, const std::string& value) {
  for (size_t at = 0; (at = value.find('@', at)) != value.npos; ++at) {
    size_t end = at + 1;
    while (end < value.size() && name_char(value[end])) ++end;
    if (end > at + 1 && end < value.size() && value[end] == '@' && !(value[at + 1] >= '0' && value[at + 1] <= '9')) return value.substr(at, end - at + 1) + " that nothing has filled in";
  }
  if (contains(value, "@@")) return "@@ where something was not filled in";
  if (contains(value, "$<")) return "a generator expression of CMake";
  if (contains(value, "-NOTFOUND")) return "the result of a search in CMake that failed";
  const bool names = field == "requires" || field == "requires.private", flags = field == "libs" || field == "libs.private" || field == "cflags";
  if (!names && !flags) return {};
  if (contains(value, ";") && value.find_first_of("\"'\\") == value.npos) return "a CMake list with semicolons";
  if (field != "cflags" && contains(value, "::")) return "the name of a CMake target";
  if (flags)
    for (const auto& f : shell_split(value)) {
      if (f.starts_with("-l/") || (f.starts_with("-l") && f.size() > 4 && f[3] == ':' && f[4] == '/')) return "a full path behind -l";
      if (f == "-l" && value.ends_with("-l")) return "-l without a name";
    }
  return {};
}

Report check_pkg_config(const Options& opt, std::unique_ptr<Workspace>& now) {
  Report r;
  try {
    if (!now) {
      auto ws = std::make_unique<Workspace>(opt);
      if (opt.prefix.empty()) ws->build_and_install();
      now = std::move(ws);
    }
    r = PkgConfig(opt, *now).run();
    if (interrupted()) r.stopped = "interrupted";
  } catch (const CheckStopped& e) {
    r = Report();
    r.stopped = e.what();
  }
  r.build = "pkg-config";
  return r;
}
