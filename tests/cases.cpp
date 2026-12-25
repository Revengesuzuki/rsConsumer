// SPDX-License-Identifier: GPL-3.0-or-later
#include <functional>
#include <iostream>
#include <map>

#include <unistd.h>

#include "process.h"

namespace {

using Files = std::map<std::string, std::string>;

struct Case {
  Files files;
  int exit_code = 0;
  std::vector<std::string> expect;             // has to be in the output
  std::vector<std::string> reject;             // must not be in the output
  std::vector<std::string> args;               // after the source folder
  std::function<bool(const fs::path&)> after;  // extra check, gets the source folder
};

const std::string kHead = "cmake_minimum_required(VERSION 3.20)\nproject(toy VERSION 1.0 LANGUAGES CXX)\n";
const std::string kInstall =
    "install(DIRECTORY include/ DESTINATION include)\n"
    "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n";
const std::string kConfig = "include(\"${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake\")\n";
const std::string kInstallConfig = "install(FILES toyConfig.cmake DESTINATION lib/cmake/toy)\n";
const std::string kStatic =
    "add_library(toy STATIC toy.cpp)\n"
    "target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\n"
    "install(TARGETS toy EXPORT toyTargets)\n";

Files toy() {
  return {{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig},
          {"toyConfig.cmake", kConfig},
          {"toy.cpp", "#include <toy/toy.h>\nint toy() { return 1; }\n"},
          {"include/toy/toy.h", "#pragma once\n#include <vector>\n#include \"part.h\"\nint toy();\n"},
          {"include/toy/part.h", "#pragma once\nstruct Part {};\n"}};
}

Files toy_with(const Files& changes) {
  Files f = toy();
  for (const auto& [name, text] : changes) f[name] = text;
  return f;
}

std::map<std::string, Case> cases() {
  std::map<std::string, Case> c;

  c["healthy"] = {toy(), 0, {"built a consumer for toy::toy", "Nothing found in 1 target."}, {"Not checked", "Notes"}, {}, {}};

  c["healthy_static_dependency"] = {
      toy_with({{"CMakeLists.txt", kHead + "find_package(Threads REQUIRED)\n" + kStatic +
                                       "target_link_libraries(toy PRIVATE Threads::Threads)\n" + kInstall + kInstallConfig},
                {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\n" + kConfig}}),
      0, {"Nothing found"}, {}, {}, {}};

  c["healthy_header_only"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\n"
                                           "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n"
                                           "install(TARGETS toy EXPORT toyTargets)\n" + kInstall + kInstallConfig}}),
      0, {"Nothing found"}, {}, {}, {}};

  Files components = toy_with({{"toyConfig.cmake",
                                "if(NOT toy_FIND_COMPONENTS)\n  message(FATAL_ERROR \"name a component\")\nendif()\n" + kConfig}});
  c["healthy_components"] = {components, 0, {"Nothing found"}, {}, {"--components", "core"}, {}};

  c["healthy_overwrites_dir"] = {toy_with({{"toyConfig.cmake", kConfig + "set(toy_DIR \"\")\n"}}), 0, {"Nothing found"}, {}, {}, {}};

  c["healthy_install_code"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                       "install(CODE \"set(where data)\nset(where \\\"\\${CMAKE_INSTALL_PREFIX}/\\${where}\\\")\n"
                                       "file(INSTALL \\\"${CMAKE_SOURCE_DIR}/toy.cpp\\\" DESTINATION \\\"\\${where}\\\")\")\n"}}),
      0, {"Nothing found"}, {}, {}, {}};

  // These headers do not compile alone, and that is normal.
  c["healthy_unreached_umbrella"] = {
      toy_with({{"include/toy/body.inl", "this is not C++ alone\n"},
                {"include/toy/only_inside.h", "#ifndef TOY_H\n#error include toy.h instead\n#endif\n"},
                {"include/toy/windows_only.h", "#pragma once\n#ifdef _WIN32\n#include \"win/impl.h\"\n#endif\n"},
                {"src/win/impl.h", "\n"}}),
      0, {"Nothing found"}, {"missing-header"}, {}, {}};

  c["missing_header"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/toy.h DESTINATION include/toy)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig}}),
      1, {"[missing-header] #include <toy/toy.h>", "<prefix>/include/toy/toy.h:3 asks for \"part.h\"", "<source>/include/toy/part.h"},
      {}, {}, {}};

  c["generated_header_missing"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(WRITE ${CMAKE_BINARY_DIR}/gen/toy/version.h \"#define V 1\\n\")\n" + kStatic +
                                       "target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/gen>)\n" +
                                       kInstall + kInstallConfig},
                {"include/toy/part.h", "#pragma once\n#include <toy/version.h>\n"}}),
      1, {"[missing-header]", "<build>/gen/toy/version.h"}, {}, {}, {}};

  // The author's build has one more include folder than the consumer gets.
  c["wrong_include_path"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_include_directories(toy PRIVATE include/toy)\n" + kInstall + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\n#include <part.h>\n"}}),
      1, {"[missing-header]", "installed as <prefix>/include/toy/part.h"}, {}, {}, {}};

  c["private_header_missing"] = {
      toy_with({{"include/toy/detail/x.h", "#include \"y.h\"\n"}, {"src/y.h", "\n"}}),
      0, {"Notes", "[missing-header]", "private, experimental or deprecated"}, {"Findings"}, {}, {}};

  c["forgotten_dependency"] = {
      toy_with({{"CMakeLists.txt", kHead + "find_package(Threads REQUIRED)\n" + kStatic +
                                       "target_link_libraries(toy PRIVATE Threads::Threads)\n" + kInstall + kInstallConfig}}),
      1, {"[forgotten-dependency] target toy::toy", "links to Threads::Threads", "NO consumer builds for toy::toy"},
      {"built a consumer"}, {}, {}};

  Files with_module = toy_with(
      {{"CMakeLists.txt", kHead + "list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)\nfind_package(Odd REQUIRED)\n" + kStatic +
                              kInstall + kInstallConfig},
       {"cmake/FindOdd.cmake", "set(Odd_FOUND 1)\n"},
       {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(Odd)\n" + kConfig}});
  c["find_module_not_installed"] = {with_module, 1, {"[find-module-not-installed]", "cmake/FindOdd.cmake"}, {}, {}, {}};

  c["dependency_not_here"] = {
      toy_with({{"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(NoSuchThing)\n" + kConfig}}),
      2, {"[dependency-not-here]", "NoSuchThing", "No target could be tried"}, {"Findings"}, {}, {}};

  c["build_path_leak"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", "# made in @CMAKE_BINARY_DIR@\nset(TOY_DATA \"@CMAKE_BINARY_DIR@/data\")\n" + kConfig}}),
      1, {"[leaked-path] <prefix>/lib/cmake/toy/toyConfig.cmake:2", "<build>/data", "author's build folder"}, {}, {}, {}};

  c["source_header_leak"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(gen.h.in ${CMAKE_BINARY_DIR}/gen.h @ONLY)\n" + kStatic +
                                       "install(FILES ${CMAKE_BINARY_DIR}/gen.h DESTINATION include/toy)\n" + kInstall + kInstallConfig},
                {"gen.h.in", "#include \"@CMAKE_SOURCE_DIR@/include/toy/part.h\"\n"}}),
      1, {"[leaked-path] <prefix>/include/toy/gen.h:1"}, {}, {}, {}};

  Files fixed = toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\n"
                                             "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n"
                                             "install(TARGETS toy EXPORT toyTargets)\n"
                                             "install(DIRECTORY include/ DESTINATION include)\n"
                                             "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/cmake/toy)\n" +
                                             kInstallConfig}});
  c["fixed_prefix"] = {fixed, 1, {"[fixed-prefix] target toy::toy", "built a consumer for toy::toy"}, {"NO consumer"}, {}, {}};
  c["fixed_prefix_allowed"] = {fixed, 0, {"Notes", "[fixed-prefix]"}, {"Findings"}, {"--allow-fixed-prefix"}, {}};

  c["include_dir_missing"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\n"
                                           "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:headers>)\n"
                                           "install(TARGETS toy EXPORT toyTargets)\n" + kInstall + kInstallConfig}}),
      1, {"[wrong-include-dir]", "<prefix>/headers"}, {}, {}, {}};

  // CMAKE_INSTALL_INCLUDEDIR is still empty on the first configure. A second
  // configure would find it in the cache and hide the mistake.
  c["no_include_dir_first_run"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\n"
                                           "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)\n"
                                           "include(GNUInstallDirs)\ninstall(TARGETS toy EXPORT toyTargets)\n" + kInstall + kInstallConfig}}),
      1, {"[headers-unreachable]"}, {}, {}, {}};

  c["wrong_config_folder"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(DIRECTORY include/ DESTINATION include)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake)\n"
                                   "install(FILES toyConfig.cmake DESTINATION lib/cmake)\n"}}),
      1, {"[config-not-found]", "toy_DIR", "built a consumer for toy::toy"}, {}, {}, {}};

  c["wrong_config_name"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall +
                                       "install(FILES toyConfig.cmake RENAME Toy-config.cmake DESTINATION lib/cmake/Toy)\n"}}),
      1, {"[config-not-found]", "Toy-config.cmake", "toy-config.cmake"}, {}, {}, {}};

  c["broken_config"] = {toy_with({{"toyConfig.cmake", "include(\"${CMAKE_CURRENT_LIST_DIR}/nope.cmake\")\n"}}),
                        1, {"[package-broken]", "nope.cmake"}, {}, {}, {}};

  c["library_by_bare_name"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(helper_impl STATIC toy.cpp)\ntarget_include_directories(helper_impl PRIVATE include)\n" + kStatic +
                                       "target_link_libraries(toy PUBLIC $<BUILD_INTERFACE:helper_impl> $<INSTALL_INTERFACE:helper>)\n" + kInstall + kInstallConfig}}),
      1, {"[library-not-found] target toy::toy"}, {}, {}, {}};

  c["one_bad_target"] = {
      toy_with({{"CMakeLists.txt", kHead + "find_package(Threads REQUIRED)\n" + kStatic +
                                       "add_library(extra INTERFACE)\ntarget_link_libraries(extra INTERFACE Threads::Threads)\n"
                                       "install(TARGETS extra EXPORT toyTargets)\n" + kInstall + kInstallConfig}}),
      1, {"built a consumer for toy::toy", "NO consumer builds for toy::extra", "1 finding."}, {}, {}, {}};

  c["config_without_targets"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall +
                                       "include(CMakePackageConfigHelpers)\n"
                                       "configure_package_config_file(toyConfig.cmake gen/toyConfig.cmake INSTALL_DESTINATION lib/cmake/toy)\n"
                                       "install(FILES ${CMAKE_BINARY_DIR}/gen/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake", "@PACKAGE_INIT@\nset(TOY_VERSION 1)\ncheck_required_components(toy)\n"}}),
      1, {"[targets-not-included]", "toyTargets.cmake defines toy::toy"}, {}, {}, {}};

  c["no_config_file"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall}}),
      1, {"[no-config-file] <prefix>/lib/cmake/toy/toyTargets.cmake"}, {}, {}, {}};

  // An adapter named after the library it adapts.
  c["adapter_same_name"] = {
      toy_with({{"include/toy/adapters/no_such_loop.h", "#include <no_such_loop.h>\n"}}),
      0, {"[external-header] no_such_loop.h"}, {"missing-header"}, {}, {}};

  c["external_header"] = {
      toy_with({{"include/toy/gpu.h", "#include <no_such_gpu.h>\n"}}),
      0, {"Not checked", "[external-header] no_such_gpu.h", "1 thing not checked"}, {"Findings"}, {}, {}};

  c["absolute_destination"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                       "install(FILES toy.cpp DESTINATION ${CMAKE_SOURCE_DIR}/outside)\n"}}),
      2, {"nothing was installed", "<source>/outside"}, {}, {}, {}};

  c["install_option_off"] = {
      toy_with({{"CMakeLists.txt", kHead + "option(TOY_INSTALL \"\" OFF)\nadd_library(toy STATIC toy.cpp)\n"
                                           "target_include_directories(toy PRIVATE include)\n"
                                           "if(TOY_INSTALL)\n  install(TARGETS toy)\nendif()\n"}}),
      2, {"wrote no files", "TOY_INSTALL"}, {}, {}, {}};

  c["no_package"] = {toy_with({{"CMakeLists.txt", kHead + kStatic}}), 2, {"no CMake package was installed"}, {}, {}, {}};

  c["broken_build"] = {toy_with({{"toy.cpp", "int toy( { }\n"}}), 2, {"the library does not build"}, {}, {}, {}};

  c["headers_alone"] = {
      toy_with({{"include/toy/list.h", "#pragma once\ninline std::vector<int> v;\n"},
                {"include/toy/detail/list.h", "#pragma once\ninline std::vector<int> v;\n"}}),
      1, {"[header-not-standalone] #include <toy/list.h>", "1 finding."}, {"detail"}, {"--headers"}, {}};

  c["prefix_with_space"] = {toy(), 0, {"Nothing found"}, {}, {}, {}};

  c["source_untouched"] = {toy(), 0, {"Nothing found"}, {}, {}, [](const fs::path& src) {
                             return list_files(src).size() == toy().size();
                           }};

  c["prefix_mode"] = {toy(), 0, {}, {}, {}, {}};
  return c;
}

int fail(const std::string& why, const std::string& output) {
  std::cerr << why << "\n--- output ---\n" << output;
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const std::string tool = fs::absolute(argv[1]).string(), name = argv[2];
  auto all = cases();
  auto it = all.find(name);
  if (it == all.end()) return fail("no such case: " + name, "");
  const Case& c = it->second;

  std::string pattern = (fs::temp_directory_path() / (name == "prefix_with_space" ? "rsc case XXXXXX" : "rsc-case-XXXXXX")).string();
  if (!mkdtemp(pattern.data())) return 2;
  const fs::path dir = pattern, src = dir / "toy", tmp = dir / "tmp";
  fs::create_directories(tmp);
  setenv("TMPDIR", tmp.c_str(), 1);
  // A stray DESTDIR must not redirect the install.
  setenv("DESTDIR", (dir / "destdir").c_str(), 1);
  for (const auto& [file, text] : c.files) write_file(src / file, text);

  std::vector<std::string> args{tool, "check", src.string()};
  if (name == "prefix_mode") {
    fs::path p = dir / "installed";
    unsetenv("DESTDIR");
    RunResult r = run({"cmake", "-S", src.string(), "-B", (dir / "b").string(), "-DCMAKE_INSTALL_PREFIX=" + p.string()}, dir, 100);
    if (r.ok()) r = run({"cmake", "--build", (dir / "b").string(), "--target", "install"}, dir, 100);
    if (!r.ok()) return fail("the toy library does not install", r.output);
    args = {tool, "check", "--prefix", p.string()};
    size_t before = list_files(p).size();
    r = run(args, dir, 200);
    if (r.code != 0 || !contains(r.output, "Nothing found in 1 target.")) return fail("healthy prefix", r.output);
    if (list_files(p).size() != before) return fail("the prefix changed", r.output);
    fs::remove(p / "include/toy/part.h");
    r = run(args, dir, 200);
    // Without the source there is no proof that the file should have been there.
    if (r.code != 0 || !contains(r.output, "[external-header] part.h")) return fail("prefix with a missing header", r.output);
    write_file(p / "include/other/part.h", "\n");
    r = run(args, dir, 200);
    if (r.code != 0 || !contains(r.output, "may be a different file")) return fail("a file with the same name", r.output);
  } else {
    args.insert(args.end(), c.args.begin(), c.args.end());
    RunResult r = run(args, dir, 280);
    if (r.code != c.exit_code) return fail("exit code " + std::to_string(r.code) + ", expected " + std::to_string(c.exit_code), r.output);
    for (const auto& s : c.expect)
      if (!contains(r.output, s)) return fail("not in the output: " + s, r.output);
    for (const auto& s : c.reject)
      if (contains(r.output, s)) return fail("should not be in the output: " + s, r.output);
    if (contains(r.output, "passed")) return fail("the word passed is never used", r.output);
    if (c.after && !c.after(src)) return fail("extra check", r.output);
  }
  if (!fs::is_empty(tmp)) return fail("temporary files were left behind", "");
  if (fs::exists(dir / "destdir")) return fail("DESTDIR was used", "");
  fs::remove_all(dir);
  return 0;
}
