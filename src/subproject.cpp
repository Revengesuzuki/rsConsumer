// SPDX-License-Identifier: GPL-3.0-or-later
#include "subproject.h"

#include <algorithm>

#include "cmake_files.h"
#include "header_files.h"

namespace {

constexpr size_t kMostHeaders = 25;

// Settings that everything in a project shares, and that a library can change
// for the project that adds it.
const char* const kSettings =
    "CMAKE_BUILD_TYPE CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE CMAKE_EXE_LINKER_FLAGS "
    "CMAKE_SHARED_LINKER_FLAGS CMAKE_C_STANDARD CMAKE_CXX_STANDARD CMAKE_POSITION_INDEPENDENT_CODE BUILD_SHARED_LIBS BUILD_TESTING "
    "CMAKE_INSTALL_PREFIX CMAKE_RUNTIME_OUTPUT_DIRECTORY CMAKE_LIBRARY_OUTPUT_DIRECTORY CMAKE_ARCHIVE_OUTPUT_DIRECTORY";

struct Target {
  std::string name, type;
  fs::path dir;  // below the source, empty for the top
  std::string export_name;
  bool excluded = false, only_c = false;
};

struct Header {
  std::string name;  // as in #include <toy/toy.h>
  bool c = false;
};

struct Library {
  std::string use;  // what consumers link to, the alias if there is one
  Target target;
  std::vector<Header> headers;
};

std::vector<std::string> fields(const std::string& line) {
  std::vector<std::string> out;
  for (size_t start = 0;;) {
    const size_t end = line.find('|', start);
    out.push_back(line.substr(start, end == line.npos ? end : end - start));
    if (end == line.npos) return out;
    start = end + 1;
  }
}

std::vector<std::string> cmake_list(const std::string& s) {
  std::vector<std::string> out;
  for (size_t start = 0; start <= s.size();) {
    const size_t end = std::min(s.find(';', start), s.size());
    if (end > start) out.push_back(s.substr(start, end - start));
    start = end + 1;
  }
  return out;
}

// Tests and examples, by a folder or a word in the name of the target.
bool extra_program(const Target& t) {
  const auto names = {"test", "tests", "testing", "unittest", "unittests", "example", "examples", "sample", "samples",
                      "benchmark", "benchmarks", "bench", "demo", "demos"};
  auto known = [&](const std::string& s) { return std::find(names.begin(), names.end(), s) != names.end(); };
  for (const auto& part : t.dir)
    if (known(lower(part.generic_string()))) return true;
  std::string word;
  for (const char c : lower(t.name) + "_") {
    if (c != '_' && c != '-' && c != '.') {
      word += c;
      continue;
    }
    if (known(word)) return true;
    word.clear();
  }
  return false;
}

// Names that many projects would give to a target. CMake allows each only once.
bool common_name(const std::string& name) {
  for (std::string_view s : {"uninstall", "doc", "docs", "documentation", "doxygen", "format", "clang-format", "lint", "check", "tidy", "clang-tidy",
                             "cppcheck", "coverage", "tests", "unittest", "unittests", "unit_tests", "example", "examples", "benchmark", "benchmarks", "demo", "dist",
                             "main", "app", "utils", "util", "common", "core"})
    if (lower(name) == s) return true;
  return false;
}

class Subproject {
 public:
  Subproject(const Options& opt, Workspace& ws) : opt_(opt), ws_(ws), app_(ws.root() / "app"), added_(app_ / "library"), probe_(ws.root() / "probe") {}

  Report run() {
    ws_.copy_source();
    fs::create_directories(app_);
    copy_folder(ws_.source(), added_);
    configure_alone();
    choose_libraries();
    unreachable_headers();
    write_consumers();
    if (!configure_app()) return std::move(report_);
    settings_and_targets();
    for (size_t i = 0; i < libraries_.size(); ++i) use(i);
    if (report_.count(Level::Error) == 0) build_everything();
    written_files();
    if (report_.usable.empty() && report_.unusable.empty())
      throw CheckStopped("no library could be used as a part of another project. The library's own build does not make them either" + first_failure_);
    return std::move(report_);
  }

 private:
  static std::string quoted(const std::string& s) { return "\"" + s + "\""; }

  std::string pretty(std::string s) const {
    for (const auto& [from, to] : {std::pair{added_, "<source>"}, {ws_.root() / "app-build", "<build>"}, {app_, "<other project>"}, {probe_, "<consumer>"}}) {
      s = replace_all(std::move(s), from.generic_string(), to);
      s = replace_all(std::move(s), fs::path(from).make_preferred().string(), to);
    }
    return ws_.pretty(std::move(s));
  }

  RunResult cmake(std::vector<std::string> args) {
    args.insert(args.begin(), "cmake");
    auto r = ::run(args, ws_.root(), opt_.timeout);
    if (interrupted()) throw CheckStopped("interrupted");
    return r;
  }

  // Everything if target is empty.
  RunResult build(const fs::path& dir, const std::string& target) {
    std::vector<std::string> args{"--build", dir.generic_string(), "--parallel", parallel_jobs(opt_)};
    if (several_configs(dir)) args.insert(args.end(), {"--config", ws_.config()});
    if (!target.empty()) args.insert(args.end(), {"--target", target});
    return cmake(std::move(args));
  }

  std::vector<std::string> evidence(const RunResult& r) const {
    std::vector<std::string> out;
    for (const auto& l : split_lines(reason(r)))
      if (!trim(l).empty() && trim(l) != ":" && out.size() < 8) out.push_back(pretty(trim(l)));
    return out;
  }

  // Writes down the targets of a folder and those below it.
  static std::string list_function(const std::string& out, const std::string& dirs) {
    return "cmake_policy(VERSION 3.20)\nfile(WRITE " + quoted(out) + " \"\")\n"
           "function(rsconsumer_list dir)\n"
           "  get_property(targets DIRECTORY \"${dir}\" PROPERTY BUILDSYSTEM_TARGETS)\n"
           "  get_property(left_out DIRECTORY \"${dir}\" PROPERTY EXCLUDE_FROM_ALL)\n"
           "  if(ARGN OR left_out)\n    set(left_out 1)\n  endif()\n"
           "  foreach(t IN LISTS targets)\n"
           "    get_target_property(type \"${t}\" TYPE)\n    get_target_property(name \"${t}\" EXPORT_NAME)\n"
           "    get_target_property(sources \"${t}\" SOURCES)\n    get_target_property(excluded \"${t}\" EXCLUDE_FROM_ALL)\n"
           "    set(c 0)\n    if(sources MATCHES \"[.]c(;|$)\" AND NOT sources MATCHES \"[.](cc|cpp|cxx|C|c[+][+]|ixx|cppm)(;|$)\")\n      set(c 1)\n    endif()\n"
           "    if(excluded OR left_out)\n      set(excluded 1)\n    else()\n      set(excluded 0)\n    endif()\n"
           "    if(NOT name)\n      set(name \"${t}\")\n    endif()\n"
           "    file(APPEND " + quoted(out) + " \"target|${t}|${type}|${dir}|${name}|${excluded}|${c}|\\n\")\n" +
           (dirs.empty() ? "" :
           "    if(type MATCHES \"^(STATIC|SHARED|INTERFACE)_LIBRARY$\")\n"
           "      file(GENERATE OUTPUT " + quoted(dirs + "/$<CONFIG>/${t}.gives") + " CONTENT \"$<TARGET_PROPERTY:${t},INTERFACE_INCLUDE_DIRECTORIES>\")\n"
           "      if(NOT type STREQUAL \"INTERFACE_LIBRARY\")\n"
           "        file(GENERATE OUTPUT " + quoted(dirs + "/$<CONFIG>/${t}.has") + " CONTENT \"$<TARGET_PROPERTY:${t},INCLUDE_DIRECTORIES>\")\n"
           "      endif()\n    endif()\n") +
           "  endforeach()\n"
           "  get_property(below DIRECTORY \"${dir}\" PROPERTY SUBDIRECTORIES)\n"
           "  foreach(d IN LISTS below)\n    rsconsumer_list(\"${d}\" ${left_out})\n  endforeach()\nendfunction()\n";
  }

  std::vector<Target> read_targets(const fs::path& file, const fs::path& source) const {
    std::vector<Target> out;
    for (const auto& line : split_lines(read_file(file))) {
      const auto f = fields(line);
      if (f.size() < 8 || f[0] != "target") continue;
      // What the library downloads is in the build folder, and not its own.
      if (!is_inside(f[3], source)) continue;
      fs::path dir = fs::path(f[3]).lexically_relative(source);
      if (dir == ".") dir.clear();
      out.push_back({f[1], f[2], dir, f[4], f[5] == "1", f[6] == "1"});
    }
    return out;
  }

  // The library as its author builds it. At the end of its CMakeLists.txt our
  // file lists the targets, and later it adds the consumers.
  void configure_alone() {
    std::string theirs;
    for (const auto& a : opt_.cmake_args)
      if (a.starts_with("-DCMAKE_PROJECT_INCLUDE=") || a.starts_with("-DCMAKE_PROJECT_INCLUDE:")) theirs = a.substr(a.find('=') + 1);
    const std::string end = (probe_ / "end.cmake").generic_string();
    write_file(probe_ / "hook.cmake",
               (theirs.empty() ? "" : "include(" + quoted(theirs) + ")\n") +
                   "get_property(rsconsumer_done GLOBAL PROPERTY rsconsumer_done)\n"
                   "if(NOT rsconsumer_done)\n  set_property(GLOBAL PROPERTY rsconsumer_done 1)\n"
                   "  get_property(rsconsumer_languages GLOBAL PROPERTY ENABLED_LANGUAGES)\n"
                   "  foreach(rsconsumer_language IN ITEMS C CXX)\n    if(NOT \";${rsconsumer_languages};\" MATCHES \";${rsconsumer_language};\")\n"
                   "      enable_language(${rsconsumer_language})\n    endif()\n  endforeach()\n"
                   "  cmake_language(DEFER DIRECTORY \"${CMAKE_SOURCE_DIR}\" CALL include " + quoted(end) + ")\nendif()\n");
    const std::string out = (probe_ / "alone.txt").generic_string();
    write_file(end, list_function(out, (probe_ / "dirs").generic_string()) +
                        "rsconsumer_list(\"${CMAKE_SOURCE_DIR}\")\n"
                        "get_directory_property(rsconsumer_dirs INCLUDE_DIRECTORIES)\n"
                        "file(APPEND " + quoted(out) + " \"top|${rsconsumer_dirs}|\\nstandard|${CMAKE_CXX_STANDARD}|\\n\")\n"
                        "include(" + quoted((probe_ / "use.cmake").generic_string()) + " OPTIONAL)\n");
    alone_ = {"-S", ws_.source().generic_string(), "-B", ws_.build().generic_string()};
    for (auto& a : library_args(opt_)) alone_.push_back(std::move(a));
    alone_.push_back("-DCMAKE_PROJECT_INCLUDE=" + (probe_ / "hook.cmake").generic_string());
    alone_.push_back("-DCMAKE_EXPORT_NO_PACKAGE_REGISTRY=ON");
    alone_.push_back("-DCMAKE_INSTALL_PREFIX=" + ws_.original_prefix().generic_string());
    step(opt_, "configuring the library");
    auto args = alone_;
    args.insert(args.end(), {"--trace-expand", "--trace-redirect=" + (probe_ / "trace.txt").generic_string()});
    if (auto r = cmake(args); !r.ok()) throw CheckStopped("the library does not configure" + pretty(reason(r)));
    if (!is_file(out)) throw CheckStopped("the CMakeLists.txt of the library does not call project(), so it cannot be a part of another project here");
    for (const auto& line : split_lines(read_file(out))) {
      const auto f = fields(line);
      if (f[0] == "top" && f.size() > 1) top_dirs_ = cmake_list(f[1]);
      if (f[0] == "standard" && f.size() > 1) standard_ = f[1];
    }
  }

  // The libraries that have an alias or are installed. If there are none, every
  // library that is not in a folder for tests or bundled projects.
  void choose_libraries() {
    const auto targets = read_targets(probe_ / "alone.txt", ws_.source());
    std::map<std::string, std::string> aliases;     // by the real name
    std::map<std::string, std::string> sets;        // the export set of a target
    std::map<std::string, std::string> namespaces;  // of an export set
    std::set<std::string> installed;
    for (const auto& line : split_lines(read_file(probe_ / "trace.txt"))) {
      const size_t at = std::min(lower(line).find("):  add_library("), lower(line).find("):  install("));
      if (at == line.npos) continue;
      const auto c = parse_cmake(std::string_view(line).substr(at + 4));
      if (c.empty()) continue;
      std::vector<std::string> a;
      for (const auto& x : c[0].args)
        for (auto& y : cmake_list(x)) a.push_back(std::move(y));
      if (c[0].name == "add_library") {
        if (a.size() == 3 && a[1] == "ALIAS")
          if (auto& old = aliases[a[2]]; old.empty() || (!contains(old, "::") && contains(a[0], "::"))) old = a[0];
        continue;
      }
      if (a.size() < 2) continue;
      auto after = [&](std::string_view key) {
        const auto it = std::find(a.begin(), a.end(), key);
        return it == a.end() || it + 1 == a.end() ? std::string() : *(it + 1);
      };
      if (a[0] == "EXPORT") namespaces[a[1]] = after("NAMESPACE");
      if (a[0] != "TARGETS") continue;
      for (size_t i = 1; i < a.size(); ++i) {
        if (std::none_of(targets.begin(), targets.end(), [&](const auto& t) { return t.name == a[i]; })) break;  // a keyword
        installed.insert(a[i]);
        sets[a[i]] = after("EXPORT");
      }
    }
    for (int round = 0; round < 2 && libraries_.empty(); ++round)
      for (const auto& t : targets) {
        if (t.type != "STATIC_LIBRARY" && t.type != "SHARED_LIBRARY" && t.type != "INTERFACE_LIBRARY") continue;
        if (third_party(t.dir)) continue;
        if (round == 0 && !installed.count(t.name) && !aliases.count(t.name)) continue;
        const auto alias = aliases.find(t.name);
        Library l{alias == aliases.end() ? t.name : alias->second, t, {}};
        l.headers = headers_of(l);
        libraries_.push_back(std::move(l));
        if (const auto s = sets.find(t.name); s != sets.end() && namespaces.count(s->second)) other_names_.emplace_back(namespaces[s->second] + t.export_name, libraries_.back().use);
      }
    if (libraries_.empty()) throw CheckStopped("the CMakeLists.txt of the library defines no library that another project could link to");
  }

  std::vector<std::string> folders_of(const std::string& target, const std::string& what) const {
    const fs::path file = probe_ / "dirs" / ws_.config() / (target + what);
    if (is_file(file)) return cmake_list(read_file(file));
    // The library can choose another build type than the one it was given.
    for (const auto& p : list_files(probe_ / "dirs"))
      if (p.filename() == file.filename()) return cmake_list(read_file(p));
    return {};
  }

  // The headers that a consumer would start from, those near the top first.
  std::vector<Header> headers_in(const std::vector<std::string>& folders, bool only_c) const {
    std::vector<std::pair<size_t, Header>> found;
    std::set<fs::path> seen;
    for (const auto& f : folders) {
      const fs::path dir = fs::path(f).lexically_normal();
      if (!dir.is_absolute() || (!is_inside(dir, ws_.source()) && !is_inside(dir, ws_.build()))) continue;
      const fs::path base = is_inside(dir, ws_.build()) ? ws_.build() : ws_.source();
      if (third_party(dir.lexically_relative(base))) continue;
      for (const auto& p : list_files(dir)) {
        const fs::path rel = p.lexically_relative(dir);
        if (!main_header(p) || private_header(rel) || third_party(rel) || any_part(rel, {"cmakefiles", ".git"}) || !seen.insert(p).second) continue;
        const std::string name = rel.generic_string();
        if (name.find_first_of("\">\n\\") != name.npos) continue;
        const bool c = only_c && p.extension() == ".h" && !has_word(read_file(p), "__cplusplus");
        found.push_back({static_cast<size_t>(std::count(name.begin(), name.end(), '/')), {name, c}});
      }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Header> out;
    for (auto& h : found)
      if (out.size() < kMostHeaders) out.push_back(std::move(h.second));
    return out;
  }

  std::vector<Header> headers_of(const Library& l) const {
    auto out = headers_in(folders_of(l.target.name, ".gives"), l.target.only_c);
    // The project that adds the library does not get the folders which the
    // library sets for its own build.
    return out.empty() ? headers_in(top_dirs_, l.target.only_c) : out;
  }

  // No library gives a header to those that link to it, but there are some in a
  // folder that is made for it.
  void unreachable_headers() {
    if (std::any_of(libraries_.begin(), libraries_.end(), [](const auto& l) { return !l.headers.empty(); })) return;
    for (const auto& l : libraries_) {
      auto dirs = folders_of(l.target.name, ".has");
      dirs.push_back((ws_.source() / l.target.dir / "include").generic_string());
      dirs.push_back((ws_.source() / "include").generic_string());
      for (const auto& d : dirs) {
        if (!lower(fs::path(d).filename().generic_string()).starts_with("include")) continue;
        const auto lost = headers_in({d}, l.target.only_c);
        if (lost.empty()) continue;
        report_.add({Level::Error, "headers-unreachable", l.use,
                     "does not give its include folder to a project that adds the source and links to it, so <" + lost[0].name + "> is not found there. "
                     "target_include_directories needs that folder as PUBLIC or INTERFACE, in $<BUILD_INTERFACE:...>.", {pretty(d)}});
        return;
      }
    }
  }

  static std::string header_target(size_t i, size_t j) { return "rsconsumer_header_" + std::to_string(i) + "_" + std::to_string(j); }
  static std::string link_target(size_t i) { return "rsconsumer_link_" + std::to_string(i); }

  // The same consumers for both builds. Nothing builds them unless asked.
  void write_consumers() {
    std::string cm;
    write_file(probe_ / "main.cpp", "int main() { return 0; }\n");
    const std::string here = probe_.generic_string() + "/";
    for (size_t i = 0; i < libraries_.size(); ++i) {
      const auto& l = libraries_[i];
      cm += "if(TARGET " + quoted(l.use) + ")\n  add_executable(" + link_target(i) + " EXCLUDE_FROM_ALL " + quoted(here + "main.cpp") + ")\n"
            "  target_link_libraries(" + link_target(i) + " PRIVATE " + quoted(l.use) + ")\n  set(all)\n";
      for (size_t j = 0; j < l.headers.size(); ++j) {
        const std::string t = header_target(i, j), file = t + (l.headers[j].c ? ".c" : ".cpp");
        write_file(probe_ / file, "#include <" + l.headers[j].name + ">\nint " + t + ";\n");
        auto add = [&](const std::string& name) {
          cm += "  add_library(" + name + " OBJECT EXCLUDE_FROM_ALL " + quoted(here + file) + ")\n"
                "  target_link_libraries(" + name + " PRIVATE " + quoted(l.use) + ")\n";
        };
        add(t);
        cm += "  list(APPEND all " + t + ")\n";
        if (!l.headers[j].c && !standard_.empty()) {
          add(t + "_standard");
          cm += "  set_target_properties(" + t + "_standard PROPERTIES CXX_STANDARD " + quoted(standard_) + ")\n";
        }
      }
      cm += "  add_custom_target(rsconsumer_headers_" + std::to_string(i) + ")\n  if(all)\n    add_dependencies(rsconsumer_headers_" + std::to_string(i) + " ${all})\n  endif()\nendif()\n";
    }
    write_file(probe_ / "use.cmake", cm);
  }

  bool configure_app() {
    const std::string out = (probe_ / "app.txt").generic_string();
    std::string names;
    for (const auto& [name, use] : other_names_) names += " " + quoted(name);
    for (const auto& l : libraries_) names += " " + quoted(l.use);
    write_file(app_ / "CMakeLists.txt",
               "cmake_minimum_required(VERSION 3.20)\nproject(other_project LANGUAGES C CXX)\n"
               "set(rsconsumer_settings " + std::string(kSettings) + ")\n"
               "foreach(v IN LISTS rsconsumer_settings)\n  set(\"rsconsumer_${v}\" \"${${v}}\")\nendforeach()\n"
               "list(APPEND CMAKE_MODULE_PATH \"${CMAKE_SOURCE_DIR}/own\")\n"
               "add_subdirectory(library)\n" + list_function(out, "") +
               "rsconsumer_list(\"${CMAKE_SOURCE_DIR}/library\")\n"
               "foreach(v IN LISTS rsconsumer_settings)\n  if(NOT \"${${v}}\" STREQUAL \"${rsconsumer_${v}}\")\n"
               "    file(APPEND " + quoted(out) + " \"change|${v}|${rsconsumer_${v}}|${${v}}|\\n\")\n  endif()\nendforeach()\n"
               "if(NOT \"${CMAKE_SOURCE_DIR}/own\" IN_LIST CMAKE_MODULE_PATH)\n"
               "  file(APPEND " + quoted(out) + " \"change|CMAKE_MODULE_PATH|<other project>/own|${CMAKE_MODULE_PATH}|\\n\")\nendif()\n"
               "foreach(t IN ITEMS" + names + ")\n  if(TARGET \"${t}\")\n    file(APPEND " + quoted(out) + " \"there|${t}|\\n\")\n  endif()\nendforeach()\n"
               "include(" + quoted((probe_ / "use.cmake").generic_string()) + ")\n");
    std::vector<std::string> args{"-S", app_.generic_string(), "-B", (ws_.root() / "app-build").generic_string()};
    for (auto& a : library_args(opt_)) args.push_back(std::move(a));
    args.push_back("-DCMAKE_EXPORT_NO_PACKAGE_REGISTRY=ON");
    args.push_back("-DCMAKE_INSTALL_PREFIX=" + (ws_.root() / "app-prefix").generic_string());
    step(opt_, "configuring another project that adds it");
    const auto r = cmake(args);
    if (r.ok()) return true;
    // Our consumers can be the reason too, for example with a library that does
    // not say where a target of its own comes from.
    add_consumers_alone();
    for (const auto& l : libraries_) report_.unusable.push_back(l.use);
    add_failure("subproject-configure", "add_subdirectory", "stops with an error, although the library configures on its own.", r);
    return false;
  }

  void settings_and_targets() {
    std::vector<std::string> extra, common;
    for (const auto& t : read_targets(probe_ / "app.txt", added_)) {
      if (t.type == "EXECUTABLE" && !t.excluded && extra_program(t)) extra.push_back(t.name);
      if (common_name(t.name)) common.push_back(t.name);
    }
    for (const auto& line : split_lines(read_file(probe_ / "app.txt"))) {
      const auto f = fields(line);
      if (f[0] == "there" && f.size() > 1) there_.insert(f[1]);
      if (f[0] != "change" || f.size() < 4) continue;
      const auto off = [](const std::string& s) { return s.empty() || lower(s) == "off" || s == "0" || lower(s) == "false" || lower(s) == "no"; };
      if ((f[1] == "BUILD_SHARED_LIBS" || f[1] == "BUILD_TESTING" || f[1] == "CMAKE_POSITION_INDEPENDENT_CODE") && off(f[2]) && off(f[3])) continue;
      report_.add({Level::Note, "changes-consumer", f[1], "of the whole project is changed by the library.",
                   {"before: " + (f[2].empty() ? "not set" : pretty(f[2])), "after: " + (f[3].empty() ? "not set" : pretty(f[3]))}});
    }
    if (!extra.empty())
      report_.add({Level::Note, "builds-extras", join(extra, ", "),
                   std::string(extra.size() == 1 ? "is" : "are") + " built in every project that adds the library. PROJECT_IS_TOP_LEVEL, or an option that is off there, can prevent that.", {}});
    for (const auto& n : common)
      report_.add({Level::Note, "common-target-name", n,
                   "is a name that other projects use too. CMake stops with an error if two targets in one project have the same name.", {}});
    for (const auto& [name, use] : other_names_)
      if (there_.count(use) && !there_.count(name))
        report_.add({Level::Note, "other-name", name,
                     "is the name after find_package. A project that adds the source has only " + use + ". add_library(" + name + " ALIAS " + use + ") would give it both.", {}});
  }

  void add_failure(const std::string& kind, const std::string& subject, const std::string& message, const RunResult& r) {
    Finding f{Level::Error, kind, subject, message, evidence(r)};
    for (auto& h : top_level_uses()) f.evidence.push_back(std::move(h));
    report_.add(std::move(f));
  }

  // The usual reason: these variables name the folders of the other project.
  std::vector<std::string> top_level_uses() const {
    std::vector<std::string> out;
    for (const auto& p : list_files(ws_.source())) {
      const fs::path rel = p.lexically_relative(ws_.source());
      if ((p.filename() != "CMakeLists.txt" && p.extension() != ".cmake") || third_party(rel)) continue;
      for (const auto& c : parse_cmake(read_file(p))) {
        if (c.name == "if" || c.name == "elseif" || c.name == "message" || c.name == "while") continue;
        for (const std::string v : {"CMAKE_SOURCE_DIR", "CMAKE_BINARY_DIR"})
          if (out.size() < 3 && std::any_of(c.args.begin(), c.args.end(), [&](const auto& a) { return contains(a, "${" + v + "}"); }))
            out.push_back(rel.generic_string() + ":" + std::to_string(c.line) + " uses " + v + ", which is a folder of the other project here. PROJECT" + v.substr(5) + " stays with the library.");
      }
    }
    return out;
  }

  // Only once, and only if something has failed.
  void add_consumers_alone() {
    if (alone_has_consumers_) return;
    if (const auto r = cmake(alone_); !r.ok())
      throw CheckStopped("the consumers cannot be added to the library's own build, to compare it" + pretty(reason(r)));
    alone_has_consumers_ = true;
  }
  bool works_alone(const std::string& target) {
    add_consumers_alone();
    return build(ws_.build(), target).ok();
  }

  void use(size_t i) {
    const auto& l = libraries_[i];
    const fs::path dir = ws_.root() / "app-build";
    if (!there_.count(l.use)) {
      report_.unusable.push_back(l.use);
      report_.add({Level::Error, "subproject-target", l.use, "is not there in a project that adds the library, but it is in the library's own build.", top_level_uses()});
      return;
    }
    step(opt_, "building a consumer for " + l.use);
    if (const auto r = build(dir, link_target(i)); !r.ok()) {
      if (works_alone(link_target(i))) {
        report_.unusable.push_back(l.use);
        add_failure("subproject-target", l.use, "does not build in a project that adds the library, but it does in the library's own build.", r);
      } else {
        if (first_failure_.empty()) first_failure_ = pretty(reason(r));
        report_.add({Level::Unchecked, "subproject-target", l.use, "does not build in the library's own build either.", evidence(r)});
      }
      return;
    }
    report_.usable.push_back(l.use);
    if (l.headers.empty() || build(dir, "rsconsumer_headers_" + std::to_string(i)).ok()) return;
    size_t failed = 0;
    for (size_t j = 0; j < l.headers.size(); ++j) {
      const std::string t = header_target(i, j), subject = "#include <" + l.headers[j].name + ">";
      const auto r = build(dir, t);
      if (r.ok()) continue;
      if (!works_alone(t)) {
        ++failed;
        continue;
      }
      if (!l.headers[j].c && !standard_.empty() && build(dir, t + "_standard").ok())
        report_.add({Level::Note, "needs-author-flags", subject,
                     "compiles only with the C++ standard of the library, " + standard_ + ". target_compile_features(" + l.target.name + " " + (l.target.type == "INTERFACE_LIBRARY" ? "INTERFACE" : "PUBLIC") +
                         " cxx_std_" + standard_ + ") would pass it on.", evidence(r)});
      else
        add_failure("subproject-header", subject, "works in the library's own build, but not in a project that adds the library and links to " + l.use + ".", r);
    }
    if (failed == l.headers.size())
      report_.add({Level::Unchecked, "headers", l.use, "none of its headers compiles alone, not in the library's own build either.", {}});
  }

  // What the other project builds without naming a target, so tests and programs
  // of the library too.
  void build_everything() {
    step(opt_, "building the other project");
    const auto r = build(ws_.root() / "app-build", "");
    if (r.ok()) return;
    if (works_alone(""))
      add_failure("subproject-build", "cmake --build", "fails in a project that adds the library, but not in the library's own build.", r);
    else
      report_.add({Level::Unchecked, "subproject-build", "cmake --build", "fails in the library's own build too, for another target than those above.", evidence(r)});
  }

  void written_files() {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(app_, ec))
      if (const std::string n = e.path().filename().generic_string(); n != "CMakeLists.txt" && n != "library")
        report_.add({Level::Note, "writes-to-consumer", n, "was written to the source folder of the project that adds the library.", top_level_uses()});
  }

  const Options& opt_;
  Workspace& ws_;
  const fs::path app_, added_, probe_;  // the other project, the library in it, and our files
  Report report_;
  std::vector<std::string> alone_;  // the arguments for the library's own build
  std::vector<std::string> top_dirs_;
  std::string standard_, first_failure_;
  std::vector<Library> libraries_;
  std::vector<std::pair<std::string, std::string>> other_names_;  // after find_package, and here
  std::set<std::string> there_;
  bool alone_has_consumers_ = false;
};

}  // namespace

Report check_subproject(const Options& opt) {
  Report r;
  try {
    Workspace ws(opt);
    r = Subproject(opt, ws).run();
  } catch (const CheckStopped& e) {
    r = Report();
    r.stopped = e.what();
  }
  r.build = "subproject";
  return r;
}
