// SPDX-License-Identifier: GPL-3.0-or-later
#include "consumer.h"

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
                             "CMAKE_OSX_DEPLOYMENT_TARGET", "CMAKE_MSVC_RUNTIME_LIBRARY"})
    if (name == s) return true;
  return name.ends_with("_ROOT") || name.ends_with("_DIR");
}

// The compiler flags that everything in a program has to agree on.
std::string shared_flags(const std::string& flags) {
  std::vector<std::string> out;
  for (const auto& f : shell_split(flags))
    if (f.starts_with("-stdlib=") || f.starts_with("-fsanitize=") || f.starts_with("/fsanitize=") || f == "-m32" || f == "-m64")
      out.push_back(f);
  return join(out, " ");
}

}  // namespace

fs::path ConsumerLab::new_project(const std::string& cmake, size_t sources) {
  fs::path dir = ws_.root() / "consumers" / std::to_string(++count_);
  write_file(dir / "CMakeLists.txt",
             "cmake_minimum_required(VERSION 3.20)\nproject(consumer LANGUAGES C CXX)\n" + cmake);
  for (size_t i = 0; i < sources; ++i)
    write_file(dir / ("use" + std::to_string(i) + ".cpp"), "int main() { return 0; }\n");
  return dir;
}

std::string ConsumerLab::find_line(const PackageConfig& pkg) const {
  std::string s = "find_package(" + pkg.name + " CONFIG REQUIRED";
  if (!opt_.components.empty()) s += " COMPONENTS " + join(opt_.components, " ");
  return s + ")\n";
}

std::vector<std::string> ConsumerLab::configure_args(const PackageConfig& pkg, const fs::path& dir, bool hint) const {
  std::vector<std::string> args{"cmake", "-S", dir.generic_string(), "-B", (dir / "build").generic_string()};
  if (!opt_.generator.empty()) args.insert(args.end(), {"-G", opt_.generator});
  std::string search = ws_.prefix().generic_string();
  for (const auto& a : opt_.cmake_args) {
    // The same compiler and the same places to look for dependencies, but no
    // library options.
    if (a.starts_with("-A") || a.starts_with("-T")) args.push_back(a);  // Visual Studio's platform and toolset
    if (!a.starts_with("-D")) continue;
    size_t eq = a.find('=');
    if (eq == a.npos) continue;
    std::string name = a.substr(2, a.find_first_of(":=") - 2), value = a.substr(eq + 1);
    if (name == "CMAKE_PREFIX_PATH")
      search += ";" + value;
    else if (shared_setting(name))
      args.push_back(a);
    else if (name == "CMAKE_C_FLAGS" || name == "CMAKE_CXX_FLAGS")
      if (std::string flags = shared_flags(value); !flags.empty()) args.push_back("-D" + name + "=" + flags);
  }
  args.push_back("-DCMAKE_PREFIX_PATH=" + search);
  args.push_back("-DCMAKE_BUILD_TYPE=" + build_type(opt_));
  args.push_back("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON");
  args.push_back("-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF");
  args.push_back("-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF");
  if (hint) {
    fs::path rel = pkg.file.parent_path().lexically_relative(ws_.prefix());
    args.push_back("-D" + pkg.name + "_DIR=" + (ws_.prefix() / rel).generic_string());
  }
  return args;
}

Probe ConsumerLab::probe(const PackageConfig& pkg, const std::vector<std::string>& names, bool hint) {
  std::string cm = find_line(pkg);
  std::string mark(kMark);
  // Not _DIR, some config files overwrite that one.
  cm += "message(STATUS \"" + mark + "config|${" + pkg.name + "_CONFIG}\")\n";
  std::string upper = pkg.name;
  for (char& c : upper)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  for (const auto& start : std::set<std::string>{pkg.name, upper})
    for (std::string v : {start + "_INCLUDE_DIRS", start + "_INCLUDE_DIR"})
      cm += "message(STATUS \"" + mark + "variable|" + v + "|${" + v + "}\")\n";
  cm += "get_property(all DIRECTORY PROPERTY IMPORTED_TARGETS)\nset(known\n";
  for (const auto& n : names) cm += "  \"" + n + "\"\n";
  cm += ")\nforeach(t IN LISTS known all)\n"
        "  if(NOT TARGET \"${t}\" OR DEFINED \"seen_${t}\")\n    continue()\n  endif()\n"
        "  set(\"seen_${t}\" 1)\n"
        "  if(t IN_LIST known)\n    set(own 1)\n  else()\n    set(own 0)\n  endif()\n"
        "  get_target_property(type \"${t}\" TYPE)\n"
        "  get_target_property(inc \"${t}\" INTERFACE_INCLUDE_DIRECTORIES)\n"
        "  get_target_property(lib \"${t}\" INTERFACE_LINK_LIBRARIES)\n"
        "  message(STATUS \"" + mark + "target|${own}|${t}|${type}|${inc}|${lib}|\")\n"
        "endforeach()\n";
  fs::path dir = new_project(cm, 0);

  Probe p;
  p.run = run(configure_args(pkg, dir, hint), dir, kConsumerTimeout);
  if (!p.run.ok()) return p;
  for (const auto& line : split_lines(p.run.output)) {
    size_t at = line.find(kMark);
    if (at == line.npos) continue;
    std::string_view rest = std::string_view(line).substr(at + kMark.size());
    if (rest.starts_with("config|")) {
      p.found = is_inside(fs::path(rest.substr(7)), ws_.prefix());
    } else if (rest.starts_with("variable|")) {
      const size_t end = rest.find('|', 9);
      if (auto dirs = split(rest.substr(end + 1), ';'); !dirs.empty())
        p.include_variables.emplace_back(rest.substr(9, end - 9), std::move(dirs));
    } else if (rest.starts_with("target|")) {
      // Fields can be empty, so cut by hand.
      std::vector<std::string> f;
      for (size_t start = 7; f.size() < 5;) {
        size_t end = rest.find('|', start);
        if (end == rest.npos) break;
        f.emplace_back(rest.substr(start, end - start));
        start = end + 1;
      }
      if (f.size() < 5) continue;
      ProbedTarget t{f[1], f[2], {}, {}};
      if (!f[3].ends_with("-NOTFOUND")) t.include_dirs = split(f[3], ';');
      if (!f[4].ends_with("-NOTFOUND")) t.links = split(f[4], ';');
      for (auto& l : t.links)  // a private link of a static library
        if (constexpr std::string_view only = "$<LINK_ONLY:"; l.starts_with(only) && l.ends_with(">"))
          l = l.substr(only.size(), l.size() - only.size() - 1);
      bool ours = f[0] == "1";
      // Targets made by a function have no readable name in the files. They
      // still belong to this package if they point into the prefix.
      for (const auto& d : t.include_dirs) ours = ours || is_inside(d, ws_.prefix());
      if (ours) p.targets.push_back(std::move(t));
    }
  }
  return p;
}

std::set<std::pair<std::string, int>> ConsumerLab::executed(const PackageConfig& pkg, bool hint) {
  fs::path dir = new_project(find_line(pkg), 0);
  auto args = configure_args(pkg, dir, hint);
  args.insert(args.end(), {"--trace", "--trace-redirect=" + (dir / "trace.txt").generic_string()});
  std::set<std::pair<std::string, int>> out;
  run(args, dir, kConsumerTimeout);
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
  std::vector<std::string> args{"cmake", "-S", dir.generic_string(), "-B", (dir / "build").generic_string()};
  if (!opt_.generator.empty()) args.insert(args.end(), {"-G", opt_.generator});
  if (run(args, dir, kConsumerTimeout).ok())
    run({"cmake", "--build", (dir / "build").generic_string(), "--config", ws_.config(), "--target", "show"}, dir, kConsumerTimeout);
  msbuild_dirs_ = split(read_file(dir / "include.txt"), ';');
  return msbuild_dirs_;
}

std::vector<TargetBuild> ConsumerLab::build(const PackageConfig& pkg, const std::vector<std::string>& targets,
                                            bool hint, bool whole, const std::vector<std::string>& extra) {
  std::string cm = find_line(pkg);
  for (size_t i = 0; i < targets.size(); ++i) {
    std::string n = std::to_string(i);
    cm += "add_executable(rsconsumer_use" + n + " use" + n + ".cpp)\n";
    if (whole)
      cm += "if(MSVC)\n  target_link_options(rsconsumer_use" + n + " PRIVATE \"/WHOLEARCHIVE:$<TARGET_FILE:" +
            targets[i] + ">\")\nelseif(APPLE)\n  target_link_options(rsconsumer_use" + n + " PRIVATE \"LINKER:-force_load,$<TARGET_FILE:" +
            targets[i] + ">\")\nelse()\n  target_link_options(rsconsumer_use" + n +
            " PRIVATE LINKER:--whole-archive \"$<TARGET_FILE:" + targets[i] +
            ">\" LINKER:--no-whole-archive)\nendif()\n";
    cm += "target_link_libraries(rsconsumer_use" + n + " PRIVATE \"" + targets[i] + "\"";
    for (const auto& x : extra) cm += " \"" + x + "\"";
    cm += ")\n";
  }
  fs::path dir = new_project(cm, targets.size());
  RunResult r = run(configure_args(pkg, dir, hint), dir, kConsumerTimeout);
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
      std::string source = (dir / ("use" + std::to_string(i) + ".cpp")).generic_string();
      for (const auto& c : commands)
        if (!c.empty() && fs::path(c.back()).generic_string() == source) out[i].compile_command = c;
    }
  }
  return out;
}
