// SPDX-License-Identifier: GPL-3.0-or-later
#include "consumer.h"

#include <algorithm>
#include <cstdlib>

#include "commands.h"

namespace {

constexpr std::string_view kMark = "@rsconsumer|";
constexpr int kConsumerTimeout = 300;

std::vector<std::string> split(std::string_view s, char sep) {
  std::vector<std::string> out;
  for (size_t start = 0; start <= s.size();) {
    size_t end = s.find(sep, start);
    if (end == s.npos) end = s.size();
    if (end > start) out.emplace_back(s.substr(start, end - start));
    start = end + 1;
  }
  return out;
}

// Settings of the library that a consumer on the same machine has too.
bool shared_setting(const std::string& name) {
  for (std::string_view s : {"CMAKE_TOOLCHAIN_FILE", "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_MODULE_PATH",
                             "CMAKE_MAKE_PROGRAM", "CMAKE_SYSROOT", "CMAKE_OSX_SYSROOT", "CMAKE_OSX_ARCHITECTURES",
                             "CMAKE_OSX_DEPLOYMENT_TARGET", "CMAKE_MSVC_RUNTIME_LIBRARY", "CMAKE_SYSTEM_NAME", "CMAKE_SYSTEM_VERSION",
                             "CMAKE_SYSTEM_PROCESSOR", "CMAKE_C_COMPILER_TARGET", "CMAKE_CXX_COMPILER_TARGET", "CMAKE_Fortran_COMPILER"})
    if (name == s) return true;
  return name.ends_with("_ROOT") || name.ends_with("_DIR") || name.starts_with("CMAKE_ANDROID_") || name.starts_with("CMAKE_FIND_ROOT_PATH");
}

// The compiler flags that everything in a program has to agree on.
std::string shared_flags(const std::string& flags) {
  std::vector<std::string> out;
  for (const auto& f : shell_split(flags))
    for (std::string_view s : {"-stdlib=", "-fsanitize=", "/fsanitize=", "-m32", "-m64", "--coverage", "-fprofile-", "-fopenmp"})
      if (f.starts_with(s)) out.push_back(f);
  return join(out, " ");
}

}  // namespace

// TOY for toy. Letters outside of ASCII stay.
static std::string capitals(std::string s) {
  for (char& c : s)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return s;
}

fs::path ConsumerLab::new_project(const std::string& cmake, size_t sources) {
  fs::path dir;
  do dir = ws_.root() / "consumers" / std::to_string(++count_);
  while (fs::exists(dir));  // another lab was there before
  write_project(dir, cmake, sources);
  return dir;
}

void ConsumerLab::write_project(const fs::path& dir, const std::string& cmake, size_t sources) const {
  // The options, a toolchain file or the environment can name another copy of a
  // package. The one in the prefix is what has to be looked at. If the library
  // installs a dependency too, its other packages get that copy as well.
  std::string names;
  if (ws_.own_prefix())
    for (const auto& c : package_configs(ws_.prefix())) names += " \"" + c.name + "\"";
  const std::string own = "get_filename_component(rsconsumer_prefix \"" + ws_.prefix().generic_string() + "\" REALPATH)\n"
      "foreach(name IN ITEMS ${rsconsumer_package}" + names + ")\n"
      "  foreach(v IN ITEMS ${name}_DIR ${name}_ROOT)\n    foreach(kind IN ITEMS normal cache)\n"
      "      get_filename_component(place \"${${v}}\" REALPATH)\n      string(TOLOWER \"${place}/\" place)\n"
      "      string(TOLOWER \"${rsconsumer_prefix}/\" here)\n      string(FIND \"${place}\" \"${here}\" at)\n"
      "      if(at EQUAL 0)\n        continue()\n      elseif(kind STREQUAL \"normal\")\n        unset(${v})\n      else()\n        unset(${v} CACHE)\n      endif()\n"
      "    endforeach()\n  endforeach()\n  unset(ENV{${name}_ROOT})\nendforeach()\n";
  // A toolchain file can replace the places to look, or allow only its own.
  write_file(dir / "CMakeLists.txt",
             "cmake_minimum_required(VERSION 3.20)\nproject(consumer LANGUAGES C CXX)\n"
             "set(rsconsumer_search \"$CACHE{CMAKE_PREFIX_PATH}\")\n"
             "if(rsconsumer_search AND NOT \"${CMAKE_PREFIX_PATH}\" STREQUAL rsconsumer_search)\n  list(PREPEND CMAKE_PREFIX_PATH ${rsconsumer_search})\nendif()\n"
             "if(rsconsumer_search AND (CMAKE_FIND_ROOT_PATH OR CMAKE_SYSROOT))\n  list(GET rsconsumer_search 0 rsconsumer_search)\n"
             "  list(APPEND CMAKE_FIND_ROOT_PATH \"${rsconsumer_search}\")\nendif()\n" + own + cmake);
  for (size_t i = 0; i < sources; ++i)
    write_file(dir / ("use" + std::to_string(i) + ".cpp"), "int main() { return 0; }\n");
}

std::string ConsumerLab::find_line(const PackageConfig& pkg) const {
  std::string s = "find_package(" + pkg.name + (pkg.version.empty() ? "" : " " + pkg.version) + " CONFIG REQUIRED";
  if (!pkg.ask.empty())
    s += " COMPONENTS " + pkg.ask;
  else if (pkg.components && !opt_.components.empty()) s += " COMPONENTS " + join(opt_.components, " ");
  s += ")\n";
  if (pkg.target_of_variables.empty()) return s;
  // What people write for such a package: target_link_libraries(... ${Foo_LIBRARIES})
  // and include_directories(${Foo_INCLUDE_DIRS}), which takes folders that are not there.
  const std::string t = "\"" + pkg.target_of_variables + "\"", own = pkg.name + "_", upper = capitals(pkg.name) + "_";
  auto first_set = [&](const std::string& to, std::initializer_list<const char*> ends) {
    std::string out = "set(" + to + ")\nforeach(v IN ITEMS";
    for (const char* e : ends) out += " " + own + e + (own == upper ? "" : " " + upper + e);
    return out + ")\n  if(NOT " + to + ")\n    set(" + to + " ${${v}})\n  endif()\nendforeach()\n";
  };
  return s + "add_library(" + t + " INTERFACE IMPORTED)\n" + first_set("rsconsumer_l", {"LIBRARIES", "LIBS", "LIBRARY"}) +
         first_set("rsconsumer_i", {"INCLUDE_DIRS", "INCLUDE_DIR"}) + first_set("rsconsumer_d", {"DEFINITIONS"}) + first_set("rsconsumer_f", {"LIBRARY_DIRS"}) +
         "target_link_libraries(" + t + " INTERFACE ${rsconsumer_l})\ntarget_compile_options(" + t + " INTERFACE ${rsconsumer_d})\n"
         "target_link_directories(" + t + " INTERFACE ${rsconsumer_f})\nforeach(i IN LISTS rsconsumer_i)\n"
         "  if(EXISTS \"${i}\")\n    target_include_directories(" + t + " INTERFACE \"${i}\")\n  endif()\nendforeach()\n";
}

// CMake reads relative places to search from the source folder of the project.
// The small projects are somewhere else.
std::string ConsumerLab::full_paths(const std::string& value) const {
  const fs::path base = fs::absolute(opt_.source.empty() ? fs::path(".") : opt_.source);
  std::vector<std::string> out;
  for (const auto& v : split(value, ';'))
    out.push_back(fs::path(v).is_relative() && fs::exists(base / v) ? (base / v).lexically_normal().generic_string() : v);
  return join(out, ";");
}

// The toolchain file with the files that it includes, as far as their names can
// be read without running CMake.
std::string ConsumerLab::toolchain_text() const {
  std::string text;
  std::vector<fs::path> todo;
  for (const auto& a : opt_.cmake_args)
    if (a.starts_with("-DCMAKE_TOOLCHAIN_FILE")) todo.emplace_back(a.substr(a.find('=') + 1));
  if (todo.empty()) todo.emplace_back(get_env("CMAKE_TOOLCHAIN_FILE"));
  for (size_t i = 0; i < todo.size() && i < 50; ++i) {
    const std::string more = read_file(todo[i]), here = todo[i].parent_path().generic_string();
    text += more + "\n";
    for (const auto& c : parse_cmake(more)) {
      if (c.name != "include" || c.args.empty()) continue;
      fs::path file = replace_all(c.args[0], "${CMAKE_CURRENT_LIST_DIR}", here);
      if (file.is_relative()) file = todo[i].parent_path() / file;
      if (is_file(file) && std::find(todo.begin(), todo.end(), file) == todo.end()) todo.push_back(file);
    }
  }
  return cmake_code(text);
}

std::vector<std::string> ConsumerLab::settings() const {
  std::vector<std::string> args;
  const std::string toolchain = toolchain_text();
  if (!opt_.generator.empty()) args = {"-G", opt_.generator};
  // A dependency that the library installs too is taken from there.
  std::set<std::string> own;
  if (ws_.own_prefix())
    for (const auto& c : package_configs(ws_.prefix())) own.insert({lower(c.name) + "_dir", lower(c.name) + "_root"});
  for (const auto& a : opt_.cmake_args) {
    // The same compiler and the same places to look for dependencies, but no
    // library options.
    if (a.starts_with("-A") || a.starts_with("-T")) args.push_back(a);  // Visual Studio's platform and toolset
    if (!a.starts_with("-D")) continue;
    size_t eq = a.find('=');
    if (eq == a.npos) continue;
    std::string name = a.substr(2, a.find_first_of(":=") - 2), value = a.substr(eq + 1);
    if (own.count(lower(name))) continue;
    if (name == "CMAKE_MODULE_PATH" || name.ends_with("_ROOT") || name.ends_with("_DIR"))
      args.push_back(a.substr(0, eq + 1) + full_paths(value));
    else if (shared_setting(name) || (!name.starts_with("CMAKE_") && !name.starts_with("BUILD_") && has_word(toolchain, name)))
      args.push_back(a);
    else if (name.starts_with("CMAKE_C_FLAGS") || name.starts_with("CMAKE_CXX_FLAGS"))
      if (std::string flags = shared_flags(value); !flags.empty()) args.push_back("-D" + name + "=" + flags);
  }
  args.push_back("-DCMAKE_BUILD_TYPE=" + build_type(opt_));
  args.push_back("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON");
  args.push_back("-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF");
  args.push_back("-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF");
  return args;
}

// CMake needs most of its time to find out about the compiler. So it does that
// once, in an empty project, and every other project starts with a copy of the
// result, as if find_package had been added to the empty one.
void ConsumerLab::start_from_empty_project(const fs::path& dir) {
  const fs::path empty = ws_.root() / "consumers/empty";
  if (!fs::exists(empty)) {
    write_project(empty, "", 0);
    std::vector<std::string> args{"cmake", "-S", empty.generic_string(), "-B", (empty / "build").generic_string()};
    for (auto& a : settings()) args.push_back(std::move(a));
    if (auto r = run(args, empty, kConsumerTimeout); !r.ok())
      throw CheckStopped("an empty project does not configure with these settings, so no consumer can be tried" + ws_.pretty(reason(r)));
  }
  several_configs_ = several_configs(empty / "build");
  // The paths in the cache can differ in the case of the drive letter, so
  // compare them from the name of the temporary folder on.
  const std::string from = ws_.root().filename().generic_string() + "/consumers/";
  write_file(dir / "build/CMakeCache.txt", replace_all(read_file(empty / "build/CMakeCache.txt"), from + "empty",
                                                       from + dir.filename().generic_string()));
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(empty / "build/CMakeFiles", ec))
    if (const std::string version = e.path().filename().string(); e.is_directory() && version[0] >= '0' && version[0] <= '9') {
      fs::create_directories(dir / "build/CMakeFiles");
      fs::copy(e.path(), dir / "build/CMakeFiles" / version, fs::copy_options::recursive, ec);
    }
}

RunResult ConsumerLab::configure(const fs::path& dir, const PackageConfig* pkg, bool hint, const std::vector<std::string>& more) {
  std::vector<std::string> args{"cmake", "-S", dir.generic_string(), "-B", (dir / "build").generic_string()};
  start_from_empty_project(dir);
  std::string search = ws_.prefix().generic_string();
  for (const auto& a : opt_.cmake_args)
    if (a.starts_with("-DCMAKE_PREFIX_PATH=") || a.starts_with("-DCMAKE_PREFIX_PATH:"))
      if (const size_t eq = a.find('='); eq != a.npos) search += ";" + full_paths(a.substr(eq + 1));
  args.push_back("-DCMAKE_PREFIX_PATH=" + search);
  // The library was built in one configuration, and CMake would complain about the others.
  if (several_configs_) args.push_back("-DCMAKE_CONFIGURATION_TYPES=" + ws_.config());
  if (pkg) args.push_back("-Drsconsumer_package=" + pkg->name);
  if (pkg && hint) args.push_back("-D" + pkg->name + "_DIR=" + pkg->file.parent_path().generic_string());
  args.insert(args.end(), more.begin(), more.end());
  return run(args, dir, kConsumerTimeout);
}

Probe ConsumerLab::probe(const PackageConfig& pkg, const std::vector<std::string>& names, bool hint, const fs::path& search) {
  std::string cm = find_line(pkg);
  std::string mark(kMark);
  // Not _DIR, some config files overwrite that one.
  cm += "message(STATUS \"" + mark + "config|${" + pkg.name + "_CONFIG}\")\n"
        "message(STATUS \"" + mark + "version|${" + pkg.name + "_CONSIDERED_VERSIONS}\")\n";
  const std::string upper = capitals(pkg.name);
  std::vector<std::string> variables{pkg.name + "_INCLUDE_DIRS", pkg.name + "_INCLUDE_DIR"};
  if (upper != pkg.name) variables.insert(variables.end(), {upper + "_INCLUDE_DIRS", upper + "_INCLUDE_DIR"});
  for (const auto& v : variables)
    cm += "message(STATUS \"" + mark + "variable|" + v + "|${" + v + "}\")\n";
  for (const auto& p : {pkg.name, upper})
    for (const char* e : {"_LIBRARIES", "_LIBS", "_LIBRARY"}) cm += "if(" + p + e + ")\n  message(STATUS \"" + mark + "libraries|" + p + e + "\")\nendif()\n";
  cm += "if(CMAKE_VERSION VERSION_LESS 3.21)\n  message(STATUS \"" + mark + "no-list\")\nendif()\n"
        "get_property(all DIRECTORY PROPERTY IMPORTED_TARGETS)\nset(known\n";
  for (const auto& n : names) cm += "  \"" + n + "\"\n";
  cm += ")\nforeach(t IN LISTS known all)\n"
        "  if(NOT TARGET \"${t}\" OR DEFINED \"seen_${t}\")\n    continue()\n  endif()\n"
        "  set(\"seen_${t}\" 1)\n"
        "  if(t IN_LIST known)\n    set(own 1)\n  else()\n    set(own 0)\n  endif()\n"
        "  get_target_property(type \"${t}\" TYPE)\n"
        "  get_target_property(inc \"${t}\" INTERFACE_INCLUDE_DIRECTORIES)\n"
        "  get_target_property(lib \"${t}\" INTERFACE_LINK_LIBRARIES)\n"
        "  set(languages)\n  set(files)\n  get_target_property(configs \"${t}\" IMPORTED_CONFIGURATIONS)\n"
        "  foreach(c IN LISTS configs)\n    get_target_property(file \"${t}\" \"IMPORTED_LOCATION_${c}\")\n"
        "    if(file)\n      list(APPEND files \"${file}\")\n    endif()\n"
        "    get_target_property(language \"${t}\" \"IMPORTED_LINK_INTERFACE_LANGUAGES_${c}\")\n"
        "    if(language)\n      list(APPEND languages ${language})\n    endif()\n  endforeach()\n"
        "  get_target_property(file \"${t}\" IMPORTED_LOCATION)\n  if(file)\n    list(APPEND files \"${file}\")\n  endif()\n"
        "  get_target_property(dirs \"${t}\" INTERFACE_LINK_DIRECTORIES)\n"
        "  get_target_property(exports \"${t}\" ENABLE_EXPORTS)\n  if(exports)\n    set(exports 1)\n  endif()\n"
        "  message(STATUS \"" + mark + "target|${own}|${t}|${type}|${inc}|${lib}|${files}|${dirs}|${languages}|${exports}|\")\n"
        "endforeach()\n";
  fs::path dir = new_project(cm, 0);

  Probe p;
  std::vector<std::string> more;
  if (!search.empty()) more.push_back("-DCMAKE_PREFIX_PATH=" + search.generic_string());
  p.run = configure(dir, &pkg, hint, more);
  if (!p.run.ok()) return p;
  // CMake 3.20 has no IMPORTED_TARGETS. Its trace shows the names.
  if (contains(p.run.output, mark + "no-list")) {
    dir = new_project(replace_all(cm, "set(known\n", "set(all" + traced_targets(pkg, hint, more) + ")\nset(known\n"), 0);
    p.run = configure(dir, &pkg, hint, more);
    if (!p.run.ok()) return p;
  }
  std::vector<ProbedTarget> others;
  for (const auto& line : split_lines(p.run.output)) {
    size_t at = line.find(kMark);
    if (at == line.npos) continue;
    std::string_view rest = std::string_view(line).substr(at + kMark.size());
    if (rest.starts_with("config|")) {
      p.config = fs::path(rest.substr(7)).lexically_relative(ws_.prefix());
      p.found = is_inside(fs::path(rest.substr(7)), ws_.prefix());
    } else if (rest.starts_with("version|")) {
      // The last one is that of the file it took.
      if (const auto all = split(rest.substr(8), ';'); !all.empty()) p.version = trim(all.back());
    } else if (rest.starts_with("variable|")) {
      const size_t end = rest.find('|', 9);
      if (auto dirs = split(rest.substr(end + 1), ';'); !dirs.empty())
        p.include_variables.emplace_back(rest.substr(9, end - 9), std::move(dirs));
    } else if (rest.starts_with("libraries|")) {
      p.library_variables.emplace_back(trim(rest.substr(10)));
    } else if (rest.starts_with("target|")) {
      // Fields can be empty, so cut by hand.
      std::vector<std::string> f;
      for (size_t start = 7; f.size() < 9;) {
        size_t end = rest.find('|', start);
        if (end == rest.npos) break;
        f.emplace_back(rest.substr(start, end - start));
        start = end + 1;
      }
      if (f.size() < 9) continue;
      ProbedTarget t{f[1], f[2], {}, {}, {}, split(f[7], ';'), split(f[5], ';'), {}, f[8] == "1", {}};
      // Config files written by hand often say UNKNOWN. The file name says more,
      // but not for .lib and .dll.a, which can belong to a DLL.
      if (t.type == "UNKNOWN_LIBRARY" && !t.files.empty()) {
        const std::string file = fs::path(t.files[0]).filename().generic_string();
        if (file.ends_with(".a") && !file.ends_with(".dll.a")) t.type = "STATIC_LIBRARY";
        if (file.ends_with(".so") || contains(file, ".so.") || file.ends_with(".dylib")) t.type = "SHARED_LIBRARY";
      }
      if (!f[3].ends_with("-NOTFOUND")) t.include_dirs = split(f[3], ';');
      if (!f[4].ends_with("-NOTFOUND")) t.links = split(f[4], ';');
      if (!f[6].ends_with("-NOTFOUND")) t.link_dirs = split(f[6], ';');
      for (auto& l : t.links)  // a private link of a static library
        if (constexpr std::string_view only = "$<LINK_ONLY:"; l.starts_with(only) && l.ends_with(">"))
          l = l.substr(only.size(), l.size() - only.size() - 1);
      bool ours = f[0] == "1" || t.name == pkg.target_of_variables;
      // Targets made by a function have no readable name in the files. They
      // still belong to this package if they point into the prefix.
      for (const auto* paths : {&t.include_dirs, &t.files})
        for (const auto& d : *paths) ours = ours || ws_.in_prefix(d) || (ws_.own_prefix() && is_inside(d, ws_.original_prefix()));
      for (const auto& l : t.links) ours = ours || (fs::path(l).is_absolute() && ws_.in_prefix(l)) || mentions_path(l, ws_.prefix().generic_string());
      (ours ? p.targets : others).push_back(std::move(t));
    }
  }
  // The same goes for a target that has nothing but links to one of them.
  for (bool more_found = true; more_found;) {
    more_found = false;
    for (auto t = others.begin(); t != others.end();) {
      const bool ours = std::any_of(p.targets.begin(), p.targets.end(), [&](const auto& x) { return std::find(t->links.begin(), t->links.end(), x.name) != t->links.end(); });
      if (!ours) {
        ++t;
        continue;
      }
      p.targets.push_back(std::move(*t));
      t = others.erase(t);
      more_found = true;
    }
  }
  find_named_files(pkg, hint, more, p.targets);
  return p;
}

// CMake does not say what these files are, so nothing else would look at them.
void ConsumerLab::find_named_files(const PackageConfig& pkg, bool hint, const std::vector<std::string>& more, std::vector<ProbedTarget>& targets) {
  std::vector<ProbedTarget*> some;
  for (auto& t : targets) {
    const std::string links = join(t.links, ";");
    if (contains(links, "/") || contains(links, "$<") || !t.link_dirs.empty()) some.push_back(&t);
  }
  if (some.empty()) return;
  // Only CMake can tell what an expression such as $<$<CONFIG:Release>:...> gives.
  // It refuses those for the linker here, so what they contain is taken.
  std::string cm = find_line(pkg);
  for (size_t i = 0; i < some.size(); ++i)
    cm += "set(all)\nforeach(p IN ITEMS LINK_DIRECTORIES LINK_LIBRARIES)\n  get_target_property(v \"" + some[i]->name + "\" INTERFACE_${p})\n"
          "  if(v)\n    string(REGEX REPLACE \"[$]<LINK_(ONLY:|(GROUP|LIBRARY):[^,>]*,)\" \"$<1:\" v \"${v}\")\n    string(APPEND all \"${v}\")\n  endif()\n"
          "  string(APPEND all \"\\n\")\nendforeach()\n"
          "file(GENERATE OUTPUT \"${CMAKE_BINARY_DIR}/links" + std::to_string(i) + ".txt\" CONTENT \"${all}\")\n";
  const fs::path dir = new_project(cm, 0);
  if (!configure(dir, &pkg, hint, more).ok()) return;
  for (size_t i = 0; i < some.size(); ++i) {
    const auto lines = split_lines(read_file(dir / "build" / ("links" + std::to_string(i) + ".txt")));
    if (lines.size() < 2) continue;
    std::vector<std::string> folders = split(lines[0], ';'), names;
    auto add = [&](const std::string& file) {
      const std::string name = fs::path(file).filename().generic_string();
      const bool library = (name.ends_with(".a") && !name.ends_with(".dll.a")) || name.ends_with(".so") || contains(name, ".so.") || name.ends_with(".dylib");
      auto& out = some[i]->named_files;
      if (library && ws_.in_prefix(file) && is_file(file) && std::find(out.begin(), out.end(), file) == out.end()) out.push_back(file);
    };
    // The libraries of a LINK_GROUP can have commas between them.
    std::string all;
    for (const auto& item : split(lines[1], ';')) all += (is_file(item) || item.starts_with("-") ? item : replace_all(item, ",", ";")) + ";";
    if (!contains(join(some[i]->links, ";"), "$<LINK_GROUP:")) some[i]->link_items = split(all, ';');
    for (const auto& item : split(all, ';')) {
      if (fs::path(item).is_absolute()) add(item);
      else if (item.starts_with("-"))
        for (const auto& flag : shell_split(item)) {
          if (flag.starts_with("-L")) folders.push_back(flag.substr(2));
          if (flag.starts_with("-l")) names.push_back(flag.substr(2));
        }
      else if (!contains(item, "::")) names.push_back(item);
    }
    for (const auto& n : names) {
      bool found = false;
      for (const auto& f : folders)
        for (const char* end : {".so", ".dylib", ".dll.a", ".a"})
          if (const std::string file = f + "/lib" + n + end; !found && is_file(file)) {
            found = true;
            add(file);
          }
    }
  }
}

// The names that the package gave to add_library(<name> ... IMPORTED) or add_executable.
std::string ConsumerLab::traced_targets(const PackageConfig& pkg, bool hint, std::vector<std::string> more) {
  const fs::path dir = new_project(find_line(pkg), 0);
  more.insert(more.end(), {"--trace-expand", "--trace-redirect=" + (dir / "trace.txt").generic_string()});
  configure(dir, &pkg, hint, more);
  std::string out;
  for (const auto& line : split_lines(read_file(dir / "trace.txt")))
    if (const size_t at = std::min(line.find("):  add_library("), line.find("):  add_executable(")); at != line.npos)
      if (const auto c = parse_cmake(std::string_view(line).substr(at + 4)); !c.empty() && !c[0].args.empty() && std::find(c[0].args.begin(), c[0].args.end(), "IMPORTED") != c[0].args.end())
        out += " \"" + c[0].args[0] + "\"";
  return out;
}

RunResult ConsumerLab::ask(const PackageConfig& pkg, const std::string& more) { return ask_plainly(pkg, find_line(pkg) + more); }

RunResult ConsumerLab::ask_plainly(const PackageConfig& pkg, const std::string& text) { return configure(new_project(text, 0), &pkg, false); }

OtherProject ConsumerLab::other_project(const PackageConfig& pkg, const std::vector<std::string>& targets, bool hint, bool with_c, bool settings, bool twice) {
  const std::string source = std::string(kMark) + "source|", change = std::string(kMark) + "change|";
  // The first ones count only if the project has set them itself.
  const std::string variables = "CMAKE_CXX_STANDARD CMAKE_C_STANDARD CMAKE_BUILD_TYPE BUILD_SHARED_LIBS CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE CMAKE_EXE_LINKER_FLAGS "
      "CMAKE_SHARED_LINKER_FLAGS CMAKE_POSITION_INDEPENDENT_CODE CMAKE_FIND_LIBRARY_SUFFIXES CMAKE_FIND_LIBRARY_PREFIXES CMAKE_INSTALL_PREFIX "
      "CMAKE_RUNTIME_OUTPUT_DIRECTORY CMAKE_LIBRARY_OUTPUT_DIRECTORY CMAKE_ARCHIVE_OUTPUT_DIRECTORY PROJECT_NAME";
  const std::string properties = "COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES LINK_DIRECTORIES LINK_OPTIONS";
  std::string cm;
  if (settings) cm += "set(CMAKE_CXX_STANDARD 23)\nset(CMAKE_C_STANDARD 99)\nlist(APPEND CMAKE_MODULE_PATH \"${CMAKE_SOURCE_DIR}/own\")\nlist(APPEND CMAKE_PREFIX_PATH \"${CMAKE_SOURCE_DIR}/own\")\n";
  cm += "foreach(v IN ITEMS " + variables + ")\n  set(\"rsconsumer_${v}\" \"${${v}}\")\nendforeach()\n"
        "foreach(v IN ITEMS " + properties + ")\n  get_directory_property(\"rsconsumer_${v}\" ${v})\nendforeach()\n" + find_line(pkg) +
        "foreach(v IN ITEMS " + variables + ")\n  if(NOT \"${${v}}\" STREQUAL \"${rsconsumer_${v}}\" AND NOT (\"${v}\" MATCHES \"STANDARD|BUILD_TYPE\" AND \"${rsconsumer_${v}}\" STREQUAL \"\"))\n"
        "    message(STATUS \"" + change + "${v}|${rsconsumer_${v}}|${${v}}|\")\n  endif()\nendforeach()\n"
        "foreach(v IN ITEMS " + properties + ")\n  get_directory_property(now ${v})\n  if(NOT \"${now}\" STREQUAL \"${rsconsumer_${v}}\")\n"
        "    message(STATUS \"" + change + "${v}|${rsconsumer_${v}}|${now}|\")\n  endif()\nendforeach()\n";
  if (settings)
    cm += "foreach(v IN ITEMS CMAKE_MODULE_PATH CMAKE_PREFIX_PATH)\n  if(NOT \"${CMAKE_SOURCE_DIR}/own\" IN_LIST ${v})\n    message(STATUS \"" + change + "${v}|<folder of the consumer>|${${v}}|\")\n  endif()\nendforeach()\n";
  if (!with_c && !targets.empty()) {
    cm += "get_property(languages GLOBAL PROPERTY ENABLED_LANGUAGES)\nforeach(t IN ITEMS";
    for (const auto& t : targets) cm += " \"" + t + "\"";
    cm += ")\n  get_target_property(sources \"${t}\" INTERFACE_SOURCES)\n  if(sources MATCHES \"([^;]*[.]c)(>|;|$)\" AND NOT \"C\" IN_LIST languages)\n"
          "    message(STATUS \"" + source + "${t}|${CMAKE_MATCH_1}\")\n  endif()\nendforeach()\n";
  }
  if (twice) cm += find_line(pkg);
  const fs::path dir = new_project(cm, 0);
  std::vector<std::string> more;
  if (!with_c) {
    write_file(dir / "CMakeLists.txt", replace_all(read_file(dir / "CMakeLists.txt"), "project(consumer LANGUAGES C CXX)", "project(consumer LANGUAGES CXX)"));
    more.push_back("-UCMAKE_C_COMPILER*");
  }
  OtherProject out{configure(dir, &pkg, hint, more), {}, {}};
  for (const auto& line : split_lines(out.run.output)) {
    if (const size_t at = line.find(source); at != line.npos) {
      if (const auto parts = split(std::string_view(line).substr(at + source.size()), '|'); parts.size() == 2) out.sources.emplace_back(parts[0], trim(parts[1]));
    } else if (const size_t from = line.find(change); from != line.npos) {
      const std::string rest = line.substr(from + change.size());
      const size_t one = rest.find('|'), two = rest.find('|', one + 1), three = rest.rfind('|');
      if (one != rest.npos && two != rest.npos && three > two) out.changes.push_back({rest.substr(0, one), rest.substr(one + 1, two - one - 1), rest.substr(two + 1, three - two - 1)});
    }
  }
  return out;
}

std::set<std::pair<std::string, int>> ConsumerLab::executed(const PackageConfig& pkg, bool hint) {
  fs::path dir = new_project(find_line(pkg), 0);
  std::set<std::pair<std::string, int>> out;
  configure(dir, &pkg, hint, {"--trace", "--trace-redirect=" + (dir / "trace.txt").generic_string()});
  for (const auto& line : split_lines(read_file(dir / "trace.txt"))) {  // file.cmake(12):  set(X 1 )
    const size_t end = line.find("):  "), start = line.rfind('(', end);
    if (end == line.npos || start == line.npos) continue;
    out.emplace(fs::path(line.substr(0, start)).lexically_normal().generic_string(), std::atoi(line.c_str() + start + 1));
  }
  return out;
}

const std::vector<std::string>& ConsumerLab::msbuild_include_dirs() {
  if (asked_msbuild_) return msbuild_dirs_;
  asked_msbuild_ = true;
  fs::path dir = new_project("add_custom_target(show COMMAND \"${CMAKE_COMMAND}\" -P \"${CMAKE_SOURCE_DIR}/show.cmake\" VERBATIM)\n", 1);
  write_file(dir / "show.cmake", "file(WRITE \"${CMAKE_CURRENT_LIST_DIR}/include.txt\" \"$ENV{INCLUDE}\")\n");
  if (configure(dir, nullptr, false).ok())
    run({"cmake", "--build", (dir / "build").generic_string(), "--config", ws_.config(), "--target", "show"}, dir, kConsumerTimeout);
  msbuild_dirs_ = split(read_file(dir / "include.txt"), ';');
  return msbuild_dirs_;
}

std::vector<TargetBuild> ConsumerLab::build(const PackageConfig& pkg, const std::vector<std::string>& targets,
                                            bool hint, const std::vector<Whole>& whole, const std::vector<std::string>& extra,
                                            const std::string& after_find) {
  std::string cm = find_line(pkg) + after_find;
  const std::string ending = program_in_c_ ? ".c" : ".cpp";
  for (size_t i = 0; i < targets.size(); ++i) {
    std::string n = std::to_string(i);
    // Only plugins can link to a program.
    cm += "set(type)\nif(TARGET \"" + targets[i] + "\")\n  get_target_property(type \"" + targets[i] + "\" TYPE)\nendif()\n"
          "if(type STREQUAL \"EXECUTABLE\")\n  add_library(rsconsumer_use" + n + " MODULE use" + n + ending + ")\n"
          "else()\n  add_executable(rsconsumer_use" + n + " use" + n + ending + ")\nendif()\n";
    if (!whole.empty()) {
      std::string msvc, apple, files;
      for (const auto& w : whole[i]) {
        const std::string file = fs::path(w).is_absolute() ? w : "$<TARGET_FILE:" + w + ">";
        msvc += " \"/WHOLEARCHIVE:" + file + "\"";
        apple += " \"LINKER:-force_load," + file + "\"";
        files += " \"" + file + "\"";
      }
      const std::string options = "  target_link_options(rsconsumer_use" + n + " PRIVATE";
      cm += "if(MSVC)\n" + options + msvc + ")\nelseif(APPLE)\n" + options + apple + ")\nelse()\n" + options +
            " LINKER:--whole-archive" + files + " LINKER:--no-whole-archive)\nendif()\n";
      // With link-time optimization the linker would drop functions that nobody
      // calls, and say nothing about what they lack. It would also leave out a
      // shared library that nobody calls.
      cm += "if(UNIX AND NOT APPLE)\n" + options + " LINKER:--export-dynamic LINKER:--no-as-needed)\nendif()\n";
    } else {
      // Some systems set this for every program. Without it, a shared library
      // that this empty program does not need could stop the link.
      cm += "if(UNIX AND NOT APPLE)\n  target_link_options(rsconsumer_use" + n + " PRIVATE LINKER:--as-needed)\nendif()\n";
    }
    cm += "target_link_libraries(rsconsumer_use" + n + " PRIVATE \"" + targets[i] + "\"";
    for (const auto& x : extra) cm += " \"" + x + "\"";
    cm += ")\n";
  }
  fs::path dir = new_project(cm, targets.size());
  if (program_in_c_) write_file(dir / "use0.c", "int main(void) { return 0; }\n");
  RunResult r = configure(dir, &pkg, hint);
  bool configured = r.ok();
  if (configured) r = run({"cmake", "--build", (dir / "build").generic_string(), "--config", ws_.config()}, dir, kConsumerTimeout);

  std::vector<TargetBuild> out(targets.size(), TargetBuild{r, {}});
  if (configured) {
    auto commands = build_commands(dir / "build", dir / "build", ws_.config());
    // MSBuild knows where the standard headers are and tells only the compiler.
    if (!fs::exists(dir / "build/compile_commands.json"))
      for (auto& c : commands)
        for (const auto& d : msbuild_include_dirs()) c.insert(c.end() - 1, "/I" + d);
    for (size_t i = 0; i < out.size() && i < commands.size(); ++i) {
      // Match by source name, the order in the file is up to the generator.
      std::string source = (dir / ("use" + std::to_string(i) + ending)).generic_string();
      for (const auto& c : commands)
        if (!c.empty() && fs::path(c.back()).generic_string() == source) out[i].compile_command = c;
    }
  }
  return out;
}

TargetBuild ConsumerLab::empty_program(bool in_c) {
  const std::string source = in_c ? "use0.c" : "use0.cpp";
  const fs::path dir = new_project("add_executable(rsconsumer_use0 " + source + ")\n", in_c ? 0 : 1);
  if (in_c) write_file(dir / source, "int main(void) { return 0; }\n");
  TargetBuild out{configure(dir, nullptr, false), {}};
  if (!out.run.ok()) return out;
  out.run = run({"cmake", "--build", (dir / "build").generic_string(), "--config", ws_.config()}, dir, kConsumerTimeout);
  if (const auto commands = build_commands(dir / "build", dir / "build", ws_.config()); !commands.empty()) out.compile_command = commands.front();
  return out;
}

std::string ConsumerLab::linker_flags() const { return cache_value(ws_.root() / "consumers/empty/build", "CMAKE_EXE_LINKER_FLAGS"); }

TargetBuild ConsumerLab::build_c(const PackageConfig& pkg, const std::string& target, bool hint, const Whole& whole) {
  program_in_c_ = true;
  TargetBuild out = build(pkg, {target}, hint, {whole}).front();
  program_in_c_ = false;
  return out;
}

RunResult ConsumerLab::build_in_place(const PackageConfig& pkg, const ProbedTarget& target, Whole files, bool hint, const std::string& without) {
  std::string cm = find_line(pkg) + "add_executable(rsconsumer_use0 use0.cpp)\ntarget_link_directories(rsconsumer_use0 PRIVATE $<TARGET_PROPERTY:" + target.name +
                   ",INTERFACE_LINK_DIRECTORIES>)\ntarget_link_libraries(rsconsumer_use0 PRIVATE";
  for (const auto& item : target.link_items) {
    if (item == without) continue;
    // Some lists name a library twice. The first place counts.
    const bool here = std::erase(files, item) > 0;
    cm += here ? " -Wl,--whole-archive \"" + item + "\" -Wl,--no-whole-archive" : " \"" + item + "\"";
  }
  const fs::path dir = new_project(cm + ")\n", 1);
  RunResult r = configure(dir, &pkg, hint);
  if (r.ok()) r = run({"cmake", "--build", (dir / "build").generic_string(), "--config", ws_.config()}, dir, kConsumerTimeout);
  return r;
}

// Words that a function or a loop of these files can take for the name of a
// package that defines one of the missing targets.
static std::set<std::string> possible_names(const std::vector<CMakeCommand>& commands, const std::vector<std::string>& missing) {
  std::set<std::string> functions, out;
  for (const auto& c : commands)
    if ((c.name == "function" || c.name == "macro") && !c.args.empty()) functions.insert(lower(c.args[0]));
  for (const auto& c : commands) {
    const size_t first = c.name == "list" ? 2 : c.name == "set" || c.name == "foreach" ? 1 : functions.count(c.name) ? 0 : c.args.size();
    for (size_t i = first; i < c.args.size(); ++i)
      for (const auto& word : split(c.args[i], ';'))
        for (const auto& m : missing)
          if (std::all_of(word.begin(), word.end(), [](char x) { return name_char(x) || x == '-' || x == '+' || x == '.'; }) && lower(word).starts_with(lower(m.substr(0, m.find("::")))))
            out.insert(word);
  }
  return out;
}

LookupBuild ConsumerLab::build_with_lookups(const PackageConfig& pkg, const std::string& target, bool hint, const std::vector<std::string>& missing) {
  const std::string mark = std::string(kMark) + "lookup|";
  std::vector<std::string> calls;
  // The package may add the folder of its own modules under the same condition.
  std::set<std::string> modules;
  for (const auto& p : list_files(ws_.prefix()))
    if (p.extension() == ".cmake" && p.filename().generic_string().starts_with("Find")) modules.insert(p.parent_path().generic_string());
  std::string first;
  for (const auto& m : modules) first += "list(APPEND CMAKE_MODULE_PATH \"" + m + "\")\n";
  std::vector<CMakeCommand> commands;
  for (const auto& p : list_files(pkg.file.parent_path()))
    if (p.extension() == ".cmake")
      for (auto& c : parse_cmake(read_file(p))) commands.push_back(std::move(c));
  auto add = [&](const CMakeCommand& c, const std::string& name) {
    if (contains(name, "$") || lower(name) == lower(pkg.name)) return;
    const bool find = c.name == "find_package" || c.name == "find_dependency";
    std::string call = (find ? "find_package" : c.name) + "(\"" + name + "\" ", parts;
    bool in_parts = false, open = false;  // open if a variable has the names of the components
    for (size_t i = 1; i < c.args.size(); ++i) {
      const std::string& a = c.args[i];
      in_parts = in_parts || a == "COMPONENTS";
      open = open || (in_parts && contains(a, "$"));
      if (!contains(a, "$") && a != "REQUIRED" && a != "QUIET") call += "\"" + replace_all(replace_all(a, "\\", "\\\\"), "\"", "\\\"") + "\" ";
    }
    if (open)
      for (const auto& m : missing)
        if (const size_t end = m.find("::"); end != m.npos && lower(m.substr(0, end)) == lower(name)) parts += "\"" + m.substr(end + 2) + "\" ";
    if (!parts.empty()) call += "OPTIONAL_COMPONENTS " + parts;
    call = find ? call + "QUIET)\nmessage(STATUS \"" + mark + name + "|${" + name + "_FOUND}|\")\n"
                : "if(COMMAND " + c.name + ")\n  " + call + ")\nendif()\n";
    if (std::find(calls.begin(), calls.end(), call) == calls.end()) calls.push_back(call);
  };
  for (const auto& c : commands) {
    const bool find = c.name == "find_package" || c.name == "find_dependency";
    if ((!find && c.name != "pkg_check_modules" && c.name != "pkg_search_module") || c.args.empty()) continue;
    add(c, c.args[0]);
    if (find && contains(c.args[0], "$"))
      for (const auto& name : possible_names(commands, missing)) add(c, name);
  }
  if (calls.empty()) return {};
  LookupBuild out{true, build(pkg, {target}, hint, {}, {}, first + join(calls, "")).front(), {}};
  for (const auto& line : split_lines(out.build.run.output)) {
    const size_t at = line.find(mark);
    if (at == line.npos) continue;
    const auto fields = split(std::string_view(line).substr(at + mark.size()), '|');
    if (fields.size() == 1 || (fields[1] != "1" && lower(fields[1]) != "true")) out.absent.push_back(fields[0]);
  }
  return out;
}
