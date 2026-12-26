// SPDX-License-Identifier: GPL-3.0-or-later
#include <functional>
#include <iostream>
#include <map>

#include "commands.h"
#include "run.h"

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
          {"include/toy/toy.h", "#pragma once\n#include <vector>\n#include \"part.h\"\nint toy();\n#ifdef AGAIN\n#include \"part.h\"\n#endif\n"},
          {"include/toy/part.h", "#pragma once\nstruct Part {};\n"}};
}

Files toy_with(const Files& changes) {
  Files f = toy();
  for (const auto& [name, text] : changes)
    if (text.empty())
      f.erase(name);
    else
      f[name] = text;
  return f;
}

std::map<std::string, Case> cases() {
  std::map<std::string, Case> c;
  const bool msvc = msvc_style({get_env("CXX")});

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
                {"include/toy/windows_only.h", "#pragma once\n#ifdef SOME_OTHER_SYSTEM\n#include \"win/impl.h\"\n#endif\n"},
                {"src/win/impl.h", "\n"}}),
      0, {"Nothing found"}, {"missing-header"}, {}, {}};

  c["missing_header"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/toy.h DESTINATION include/toy)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig}}),
      1, {"[missing-header] #include <toy/toy.h>", "<prefix>/include/toy/toy.h:3 asks for \"part.h\"", "<source>/include/toy/part.h", "1 finding."},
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

  c["leak_in_skipped_branch"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", "if(EXISTS \"${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake\")\n  " + kConfig +
                                       "else()\n  include(\n    \"@CMAKE_BINARY_DIR@/toyTargets.cmake\")\nendif()\n"}}),
      0, {"Notes", "[leaked-path]", "a part that find_package skipped here"}, {"Findings"}, {}, {}};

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

  c["fixed_prefix_in_config"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(DIRECTORY more/ DESTINATION lib/toy/include)\n"
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"
                                       "target_include_directories(toy PRIVATE more)\n"},
                {"more/toyconfig.h", "\n"},
                {"include/toy/part.h", "#include <toyconfig.h>\n"},
                {"toyConfig.cmake.in", kConfig + "include_directories(@CMAKE_INSTALL_PREFIX@/lib/toy/include)\n"}}),
      1, {"[fixed-prefix] target toy::toy", "<old prefix>/lib/toy/include"}, {"missing-header"}, {}, {}};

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

  c["package_in_nested_prefix"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:lib/kit/include>)\n"
                                           "install(DIRECTORY include/ DESTINATION lib/kit/include)\ninstall(TARGETS toy EXPORT toyTargets)\n"
                                           "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/kit/lib/cmake/toy)\n"
                                           "install(FILES toyConfig.cmake DESTINATION lib/kit/lib/cmake/toy)\n"}}),
      0, {"Notes", "[nested-prefix]", "<prefix>/lib/kit"}, {"Findings"}, {}, {}};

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
      1, {"[targets-not-included]", "does not define toy::toy"}, {}, {}, {}};

  c["no_config_file"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall}}),
      1, {"[no-config-file] <prefix>/lib/cmake/toy/toyTargets.cmake"}, {}, {}, {}};

  // An adapter named after the library it adapts.
  c["adapter_same_name"] = {
      toy_with({{"include/toy/adapters/no_such_loop.h", "#include <no_such_loop.h>\n"}}),
      0, {"[external-header] no_such_loop.h"}, {"missing-header"}, {}, {}};

  c["private_library_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(helper STATIC helper.cpp)\n" + kStatic +
                                       "target_link_libraries(toy PRIVATE $<BUILD_INTERFACE:helper>)\n" + kInstall + kInstallConfig},
                {"helper.cpp", "int helper() { return 2; }\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint helper();\nint toy() { return helper(); }\n"}}),
      1, {"[undefined-symbols] target toy::toy", " helper(", "1 symbol neither"}, {}, {}, {}};

  c["hook_for_the_user"] = {
      toy_with({{"include/toy/toy.h", "#pragma once\nint toy();\nvoid write_this_yourself();\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint toy() { write_this_yourself(); return 1; }\n"}}),
      0, {"Notes", "[undefined-symbols]", "expects the program to define"}, {"Findings"}, {}, {}};

  // helper's header is public, so it could be taken for a hook.
  c["sibling_library_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(helper STATIC helper.cpp)\ninstall(TARGETS helper EXPORT toyTargets)\n" + kStatic +
                                       "target_link_libraries(toy PRIVATE $<BUILD_INTERFACE:helper>)\n" + kInstall + kInstallConfig},
                {"include/toy/helper.h", "int helper();\n"},
                {"helper.cpp", "int helper() { return 2; }\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint helper();\nint toy() { return helper(); }\n"}}),
      1, {"[undefined-symbols] target toy::toy", " helper("}, {"expects the program"}, {}, {}};

  // The outer library defines what the inner one lacks, on purpose.
  c["split_library"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(outer STATIC outer.cpp)\ntarget_link_libraries(outer PUBLIC toy)\n"
                                       "install(TARGETS outer EXPORT toyTargets)\n" + kInstall + kInstallConfig},
                {"outer.cpp", "int helper() { return 2; }\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint helper();\nint toy() { return helper(); }\n"}}),
      0, {"Notes", "works together with toy::outer"}, {"Findings"}, {}, {}};

  // Two export sets, and the config file loads only one of them.
  c["other_export_set_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(base STATIC base.cpp)\ninstall(TARGETS base EXPORT baseTargets)\n"
                                       "install(EXPORT baseTargets NAMESPACE base:: DESTINATION lib/cmake/toy)\n" + kStatic +
                                       "target_link_libraries(toy PUBLIC base)\n" + kInstall + kInstallConfig},
                {"base.cpp", "int base() { return 2; }\n"}}),
      1, {"[forgotten-dependency] find_package(toy)", "its targets need base::base, and"}, {}, {}, {}};

  c["no_header_installed"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PRIVATE include)\n"
                                       "install(TARGETS toy EXPORT toyTargets)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig}}),
      1, {"[no-headers] installed files", "> <source>/include/toy/toy.h"}, {}, {}, {}};

  // The only header, and it is not in a folder with a public name.
  c["only_header_not_installed"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\ninstall(TARGETS toy EXPORT toyTargets)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"toy.h", "#pragma once\n"},
                {"include/toy/toy.h", ""},
                {"include/toy/part.h", ""}}),
      1, {"[no-headers] installed files", "the source has 1.", "> <source>/toy.h"}, {}, {}, {}};

  // The source file was compiled, so the header is probably public.
  c["header_of_a_source_left_behind"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_sources(toy PRIVATE extra.cpp)\n"
                                       "install(FILES include/toy/toy.h include/toy/part.h DESTINATION include/toy)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"include/toy/extra.h", "#pragma once\nint extra();\n"},
                {"include/toy/other.h", "#pragma once\n"},
                {"extra.cpp", "#include <toy/extra.h>\nint extra() { return 3; }\n"}}),
      0, {"[left-behind] <source>/include/toy", "extra.h was not, but"}, {"Findings", "other.h"}, {}, {}};

  // It belongs to an option that is off, so this is only a note.
  Files documented = toy_with({{"CMakeLists.txt", kHead + kStatic + "if(TOY_MAIN)\n  install(FILES include/toy/toy.h DESTINATION include/toy)\nendif()\n"
                                                  "install(FILES include/toy/part.h DESTINATION include/toy)\n"
                                                  "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                               {"README.md", "# toy\n```cpp\n#include <toy/toy.h>\n#include <other.h>\n```\n"}});
  c["documented_header_missing"] = {documented, 0, {"Notes", "[documented-header] #include <toy/toy.h>", "<source>/README.md"}, {}, {}, {}};

  // Another header of that name was not installed, but the manual means this one.
  c["documented_header_has_namesake"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(kStatic, "INTERFACE:include>", "INTERFACE:include/v1>") +
                                       "install(DIRECTORY include/ DESTINATION include/v1/sub)\n"
                                       "install(FILES include/toy/toy.h include/toy/part.h DESTINATION include/v1/toy)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"c_api/toy.h", "#pragma once\nint c_toy();\n"},
                {"README.md", "`#include <toy.h>`\n"}}),
      0, {"Nothing found"}, {"documented-header"}, {}, {}};

  // Nobody lists this header, so it is not an option that is off.
  c["documented_header_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(DIRECTORY include/ DESTINATION include FILES_MATCHING PATTERN *.h PATTERN *.hpp EXCLUDE)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"include/toy/more.hpp", "#pragma once\n"},
                {"README.md", "```cpp\n#include <toy/more.hpp>\n```\n"}}),
      1, {"[documented-header] #include <toy/more.hpp>", "No CMake file mentions it."}, {}, {}, {}};

  c["macro_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy PRIVATE TOY_SIZE=4)\n" + kInstall + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\nstatic int size[TOY_SIZE];\nint toy();\n"}}),
      1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=4"}, {}, {}, {}};

  c["standard_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_CXX_STANDARD 23)\n" + kStatic + kInstall + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\n#ifdef _MSVC_LANG\n#define VERSION _MSVC_LANG\n#else\n#define VERSION __cplusplus\n#endif\n#if VERSION <= 202002L\n#error needs C++23\n#endif\nint toy();\n"}}),
      0, {"Notes", "[needs-author-flags]", msvc ? "compiles with /std:c++" : "compiles with -std=gnu++2"}, {"Findings"}, {}, {}};

  // The headers next to more/ were installed, and nothing else in more/ was.
  const std::string only_toy = "install(DIRECTORY include/ DESTINATION include PATTERN more EXCLUDE)\n"
                               "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n";
  c["folder_left_behind"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + only_toy + kInstallConfig},
                {"include/toy/a.h", "#pragma once\n"},
                {"include/toy/b.h", "#pragma once\n"},
                {"include/toy/more/extra.h", "#pragma once\n"}}),
      0, {"[left-behind] <source>/include", "4 headers in this folder were installed and toy/more/extra.h was not. No CMake file mentions it."},
      {"Findings"}, {}, {}};

  // sandbox/ is next to include/ and no header of it was installed.
  c["sandbox_is_private"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(kStatic, "/include>", ">") + "target_include_directories(toy PRIVATE ${CMAKE_SOURCE_DIR})\n"
                                       "install(FILES toy/toy.h toy/part.h toy/a.h toy/b.h DESTINATION include/toy)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"toy/toy.h", "#pragma once\n#include \"part.h\"\nint toy();\n"},
                {"toy/part.h", "#pragma once\n"},
                {"toy/a.h", "#pragma once\n"},
                {"toy/b.h", "#pragma once\n"},
                {"include/toy/toy.h", ""},
                {"include/toy/part.h", ""},
                {"sandbox/try.h", "#pragma once\n"}}),
      0, {"Nothing found"}, {"left-behind"}, {}, {}};

  // The library writes this header itself, and the manual asks for it.
  c["generated_header_documented"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(WRITE ${CMAKE_BINARY_DIR}/gen/toy.hpp \"#pragma once\\n\")\n" + kStatic +
                                       "target_include_directories(toy PRIVATE ${CMAKE_BINARY_DIR}/gen)\n" + kInstall + kInstallConfig},
                {"doc/use.md", "Write `#include <toy.hpp>` first.\n"}}),
      0, {"Notes", "[documented-header] #include <toy.hpp>", "<source>/doc/use.md", "<build>/gen/toy.hpp"}, {"Findings"}, {}, {}};

  Files left = toy();
  for (std::string n : {"a", "b", "c"}) left["include/toy/" + n + ".h"] = "#pragma once\n";
  left["include/toy/forgotten.h"] = "#pragma once\n";
  left["CMakeLists.txt"] = kHead + kStatic + kInstall + kInstallConfig;
  left["CMakeLists.txt"].replace(left["CMakeLists.txt"].find("install(DIRECTORY include/ DESTINATION include)"), 47,
                                 "install(DIRECTORY include/ DESTINATION include PATTERN forgotten.h EXCLUDE)");
  c["header_left_behind"] = {left, 0, {"[left-behind] <source>/include/toy", "forgotten.h was not"}, {"Findings"}, {}, {}};

  // The static package forgets helper, the shared one does not need it.
  c["static_build_only"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\nadd_library(helper STATIC helper.cpp)\nset_target_properties(helper PROPERTIES POSITION_INDEPENDENT_CODE ON)\n" +
                                       replace_all(kStatic, "toy STATIC", "toy") +
                                       "target_link_libraries(toy PRIVATE $<BUILD_INTERFACE:helper>)\n" + kInstall + kInstallConfig},
                {"helper.cpp", "int helper() { return 2; }\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint helper();\nint toy() { return helper(); }\n"}}),
      1, {"== static build ==", "[undefined-symbols]", "== shared build ==", "Nothing found in 1 target."}, {"same-build"},
      {"--shared-and-static"}, {}};
  c["build_type_ignored"] = {toy(), 0, {"[same-build]"}, {"Findings"}, {"--shared-and-static"}, {}};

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
      toy_with({{"include/toy/list.h", "#pragma once\nstd::vector<int> list();\n"},
                {"include/toy/detail/list.h", "#pragma once\nstd::vector<int> list();\n"}}),
      1, {"[header-not-standalone] #include <toy/list.h>", "1 finding."}, {"detail"}, {"--headers"}, {}};

  // Comments may name any path.
  c["path_in_comment"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", "include(\"${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake\") # from @CMAKE_BINARY_DIR@/x\n"
                                       "#[[ written in\n@CMAKE_BINARY_DIR@/y ]]\n"}}),
      0, {"Notes", "[leaked-path]"}, {"Findings", "skipped"}, {}, {}};

  // A path in a macro is no #include, even if a folder is called include.
  c["path_in_macro"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(gen.h.in ${CMAKE_BINARY_DIR}/gen.h @ONLY)\n" + kStatic +
                                       "install(FILES ${CMAKE_BINARY_DIR}/gen.h DESTINATION include/toy)\n" + kInstall + kInstallConfig},
                {"gen.h.in", "#define DATA \"@CMAKE_SOURCE_DIR@/include/data\"\n"}}),
      0, {"Notes", "[leaked-path] <prefix>/include/toy/gen.h"}, {"Findings"}, {}, {}};

  // The same as split_library, with a link that CMake writes as LINK_ONLY.
  c["split_library_private"] = c["split_library"];
  c["split_library_private"].files["CMakeLists.txt"] =
      replace_all(c["split_library"].files["CMakeLists.txt"], "(outer PUBLIC toy)", "(outer PRIVATE toy)");

  c["comment_after_include"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/toy.h DESTINATION include/toy)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\n#include <vector> // see src/*.h\n#include \"part.h\"\nint toy();\n"}}),
      1, {"[missing-header]", "toy.h:3 asks for \"part.h\""}, {}, {}, {}};

  // <toy/more> is a header in the source and a folder in the prefix.
  c["folder_named_like_header"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/toy.h DESTINATION include/toy)\n"
                                       "install(FILES include/toy/part.h DESTINATION include/toy/more)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\n#include <toy/more>\nint toy();\n"},
                {"include/toy/more", "#pragma once\n"}}),
      1, {"[missing-header]", "asks for \"toy/more\""}, {}, {}, {}};

  c["healthy_destdir"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                       "install(CODE \"file(INSTALL \\\"${CMAKE_SOURCE_DIR}/toy.cpp\\\" DESTINATION "
                                       "\\\"\\$ENV{DESTDIR}\\${CMAKE_INSTALL_PREFIX}/data\\\")\")\n"}}),
      0, {"Nothing found"}, {}, {}, {}};

  Files with_dep = toy_with({{"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(Dep 2.0)\n" + kConfig},
                             {"deps/lib/cmake/Dep/DepConfig.cmake", "\n"},
                             {"deps/lib/cmake/Dep/DepConfigVersion.cmake",
                              "set(PACKAGE_VERSION 2.0)\nset(PACKAGE_VERSION_COMPATIBLE 1)\n"}});
  c["healthy_separate_option"] = {with_dep, 0, {"Nothing found"}, {}, {"--", "-D", "CMAKE_PREFIX_PATH=@SOURCE@/deps"}, {}};
  with_dep["deps/lib/cmake/Dep/DepConfigVersion.cmake"] = "set(PACKAGE_VERSION 1.0)\n";
  c["dependency_too_old"] = {with_dep, 2, {"[dependency-not-here]", "asks for package Dep"}, {"Findings"},
                             {"--", "-DCMAKE_PREFIX_PATH=@SOURCE@/deps"}, {}};

  c["healthy_debug"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-DCMAKE_BUILD_TYPE=Debug"}, {}};
  c["healthy_no_build_type"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-DCMAKE_BUILD_TYPE="}, {}};
  c["healthy_own_build_type"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_BUILD_TYPE Debug)\n" + kStatic + kInstall + kInstallConfig}}),
      0, {"Nothing found"}, {}, {}, {}};

  // CMake reads this path from the source folder, the consumers are elsewhere.
  c["healthy_toolchain"] = {toy_with({{"cmake/chain.cmake", "set(TOY_CHAIN 1)\n"}}), 0, {"Nothing found"}, {},
                            {"--", "-DCMAKE_TOOLCHAIN_FILE=cmake/chain.cmake"}, {}};

  c["healthy_toolchain_option"] = c["healthy_toolchain"];
  c["healthy_toolchain_option"].args = {"--", "--toolchain", "@SOURCE@/cmake/chain.cmake"};
  c["healthy_platform"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-A", "Win32"}, {}};

  c["healthy_sanitizer"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-DCMAKE_CXX_FLAGS=-fsanitize=address"}, {}};

  // Consumers import a module, the headers in the source are private.
  c["healthy_module"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PRIVATE include)\n"
                                       "install(TARGETS toy EXPORT toyTargets)\ninstall(FILES toy.cppm DESTINATION lib/toy/modules)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"toy.cppm", "export module toy;\n"}}),
      0, {"Nothing found"}, {"no-headers"}, {}, {}};

  // Old packages set a variable instead of giving the target an include folder.
  const std::string by_variable = replace_all(kStatic, " $<INSTALL_INTERFACE:include>", "") + kInstall + kInstallConfig;
  const std::string variable = "set(TOY_INCLUDE_DIRS \"${CMAKE_CURRENT_LIST_DIR}/../../../include\")\n";
  c["include_dir_in_variable"] = {
      toy_with({{"CMakeLists.txt", kHead + by_variable}, {"toyConfig.cmake", kConfig + variable}}),
      0, {"Notes", "[headers-unreachable] TOY_INCLUDE_DIRS", "2 installed headers"}, {"Findings"}, {}, {}};
  c["variable_and_missing_header"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(by_variable, "DESTINATION include)", "DESTINATION include PATTERN part.h EXCLUDE)")},
                {"toyConfig.cmake", kConfig + variable}}),
      1, {"[missing-header]", "toy.h:3 asks for \"part.h\"", "[headers-unreachable] TOY_INCLUDE_DIRS"}, {}, {}, {}};
  c["variable_with_old_prefix"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" +
                                       replace_all(by_variable, "FILES toyConfig.cmake", "FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake")},
                {"toyConfig.cmake.in", kConfig + "set(toy_INCLUDE_DIR @CMAKE_INSTALL_PREFIX@/include)\n"}}),
      1, {"[headers-unreachable] <prefix>/include/toy/part.h", "> toy_INCLUDE_DIR is <old prefix>/include"}, {}, {}, {}};

  Files in_c = toy_with({{"CMakeLists.txt", kHead + "enable_language(C)\n" + replace_all(kStatic, "toy.cpp", "toy.c") +
                                                "target_compile_definitions(toy PRIVATE TOY_SIZE=4)\n" + kInstall + kInstallConfig},
                         {"toy.c", "#include <toy/toy.h>\nint toy(void) { return 1; }\n"},
                         {"include/toy/toy.h", "#pragma once\nstatic int size[TOY_SIZE];\nint toy(void);\n"}});
  c["macro_forgotten_in_c"] = {in_c, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=4"}, {}, {}, {}};

  // The reader of the output goes away while the library is built.
  c["closed_pipe"] = {toy(), 0, {}, {}, {}, {}};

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

  fs::path dir = make_temp_folder(fs::canonical(fs::temp_directory_path()));
  if (name == "prefix_with_space") {
    fs::rename(dir, dir.string() + " with space");
    dir += " with space";
  }
  const fs::path src = dir / "toy", tmp = dir / "tmp";
  fs::create_directories(tmp);
  for (const char* v : {"TMPDIR", "TMP", "TEMP"}) set_env(v, tmp.string());
  // A stray DESTDIR must not redirect the install.
  set_env("DESTDIR", (dir / "destdir").generic_string());
  for (const auto& [file, text] : c.files) write_file(src / file, text);
  const auto writable = fs::status(src / "toy.cpp").permissions();
  if (name == "healthy") fs::permissions(src / "toy.cpp", fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read);

  std::vector<std::string> args{tool, "check", src.string()};
  if (name == "prefix_mode") {
    fs::path p = dir / "installed";
    set_env("DESTDIR", "");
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
    for (const auto& a : c.args) args.push_back(replace_all(a, "@SOURCE@", src.generic_string()));
    if (name == "closed_pipe") args = {"sh", "-c", "\"$0\" check \"$1\" 2>&1 | head -n 1", tool, src.string()};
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
  fs::permissions(src / "toy.cpp", writable);
  fs::remove_all(dir);
  return 0;
}
