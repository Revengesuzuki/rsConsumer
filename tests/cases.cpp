// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cctype>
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

// In UTF-8. The assembler of MinGW only takes letters that the language of Windows has.
#ifdef __MINGW32__
const char* const kLetters = " \xc3\xa7\xc3\xb6\xc3\xbc (\xc3\x9f)";
#else
const char* const kLetters = " \xc3\xa7\xc4\xb1\xc4\x9f (\xc4\xb0\xc5\x9f)";
#endif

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

  // <version.h> without a folder is the project's own only if its build found it.
  c["generated_header_missing_by_name"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(WRITE ${CMAKE_BINARY_DIR}/gen/toyversion.h \"#define V 1\\n\")\n" + kStatic +
                                       "target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/gen>)\n" +
                                       kInstall + kInstallConfig},
                {"include/toy/part.h", "#pragma once\n#include <toyversion.h>\n"}}),
      1, {"[missing-header]", "<build>/gen/toyversion.h"}, {}, {}, {}};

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

  c["library_file_gone"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_link_libraries(toy PUBLIC $<INSTALL_INTERFACE:$<INSTALL_PREFIX>/lib/toy_more.lib>)\n" + kInstall + kInstallConfig}}),
      1, {"[library-not-found] target toy::toy", "      > ", "toy_more.lib"}, {"target-broken"}, {}, {}};

  // Written by hand, so CMake does not look if the file is there.
  c["library_file_misspelled"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC include)\ninstall(TARGETS toy)\n"
                                           "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig},
                {"toyConfig.cmake", "if(TARGET toy::toy)\n  return()\nendif()\nget_filename_component(top \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\nadd_library(toy::toy STATIC IMPORTED)\n"
                                    "set_target_properties(toy::toy PROPERTIES IMPORTED_LOCATION \"${top}/lib/toy2.lib\" INTERFACE_INCLUDE_DIRECTORIES \"${top}/include\")\n"}}),
      1, {"[library-not-found] target toy::toy", "toy2.lib"}, {"target-broken"}, {}, {}};

  // CMake names every target that links to the wrong one.
  const std::string core =
      "add_library(core INTERFACE)\ntarget_include_directories(core INTERFACE $<INSTALL_INTERFACE:nope>)\n"
      "add_library(middle INTERFACE)\ntarget_link_libraries(middle INTERFACE core)\ninstall(TARGETS core middle EXPORT toyTargets)\n";
  c["mistake_in_linked_target"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + core + "target_link_libraries(toy PUBLIC middle)\n" + kInstall + kInstallConfig}}),
      1, {"[wrong-include-dir] target toy::core", "toy::middle, toy::toy link to it and do not work either.", "NO consumer builds for toy::toy", "1 finding."}, {}, {}, {}};
  c["mistakes_in_two_targets"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + core + "target_link_libraries(toy PUBLIC middle)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:nope2>)\n" +
                                       kInstall + kInstallConfig}}),
      1, {"[wrong-include-dir] target toy::core", "[wrong-include-dir] target toy::toy", "2 findings."}, {"target toy::middle"}, {}, {}};

  c["mistake_in_another_package"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(core INTERFACE)\ntarget_link_libraries(core INTERFACE rsnope)\ninstall(TARGETS core EXPORT coreTargets)\n"
                                       "install(EXPORT coreTargets NAMESPACE core:: DESTINATION lib/cmake/core)\ninstall(FILES coreConfig.cmake DESTINATION lib/cmake/core)\n"
                                       "target_link_libraries(toy PUBLIC core)\n" + kInstall + kInstallConfig},
                {"coreConfig.cmake", "include(\"${CMAKE_CURRENT_LIST_DIR}/coreTargets.cmake\")\n"},
                {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(core)\n" + kConfig}}),
      1, {"[library-not-found] target core::core", "toy::toy links to it and does not work either.", "1 finding."}, {}, {}, {}};

  c["dependency_in_expression"] = {
      toy_with({{"CMakeLists.txt", kHead + "find_package(Threads REQUIRED)\n" + kStatic +
                                       "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:$<TARGET_PROPERTY:Threads::Threads,INTERFACE_INCLUDE_DIRECTORIES>>)\n" + kInstall + kInstallConfig}}),
      1, {"[forgotten-dependency] target toy::toy", "needs Threads::Threads, and"}, {"target-broken"}, {}, {}};

  c["include_dir_without_headers"] = {
      toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, "INSTALL_INTERFACE:include", "INSTALL_INTERFACE:lib")}}),
      1, {"[headers-unreachable] <prefix>/include/toy/", "hold no header"}, {}, {}, {}};

  c["headers_in_another_include_dir"] = {
      toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, "DESTINATION include)", "DESTINATION lib/toy/include)") +
                                       "install(FILES README.md DESTINATION include)\n"},
                {"README.md", "Toy.\n"}}),
      1, {"[headers-unreachable] <prefix>/lib/toy/include/toy/", "hold no header"}, {}, {}, {}};

  // The archive has only the names of the object files.
  c["thin_archive"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_CXX_ARCHIVE_CREATE \"<CMAKE_AR> qcT <TARGET> <OBJECTS>\")\n" + kStatic + kInstall + kInstallConfig}}),
      1, {"[needs-author-tree] <prefix>/lib", "thin archive"}, {}, {}, {}};

  // GNU's linker leaves out a shared library that an empty program does not need.
  const std::string shared = replace_all(kStatic, "STATIC", "SHARED");
  const std::string calls_extra = "#include <toy/toy.h>\nint extra();\nint toy() { return extra(); }\n";
  const std::string extra =
      "add_library(extra SHARED extra.cpp)\nset_target_properties(extra PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/ext VERSION 3.1 SOVERSION 3)\n"
      "target_link_directories(toy PRIVATE ${CMAKE_BINARY_DIR}/ext)\nadd_dependencies(toy extra)\ntarget_link_libraries(toy PRIVATE -lextra)\n";
  auto with_extra = [&](const std::string& code) {
    return toy_with({{"CMakeLists.txt", kHead + shared + code + kInstall + kInstallConfig}, {"toy.cpp", calls_extra}, {"extra.cpp", "int extra() { return 2; }\n"}});
  };
  c["shared_library_left_behind"] = {
      with_extra(extra), 1, {"[library-not-found] <prefix>/lib", "needs libextra.so.3", "was not installed"}, {"undefined-symbols"}, {}, {}};
  c["shared_library_in_folder"] = {
      with_extra(extra + "install(TARGETS extra DESTINATION lib/toy)\n"), 1, {"[library-not-found] <prefix>/lib", "installed as <prefix>/lib/toy/libextra.so.3"}, {"undefined-symbols"}, {}, {}};
  c["healthy_shared_in_folder"] = {
      with_extra(extra + "install(TARGETS extra DESTINATION lib/toy)\nset_target_properties(toy PROPERTIES INSTALL_RPATH $ORIGIN/toy:$ORIGIN/../lib/toy)\n"), 0, {"Nothing found"}, {"Notes", "Not checked"}, {}, {}};
  c["configs_shared_left_behind"] = {
      with_extra(replace_all(extra, "-lextra", "$<TARGET_LINKER_FILE:extra>") + "set_target_properties(toy extra PROPERTIES DEBUG_POSTFIX d)\n"), 1,
      {"[library-not-found] <prefix>/lib", "needs libextrad.so.3"}, {"undefined-symbols"}, {"-G", "Ninja Multi-Config", "--", "-DCMAKE_BUILD_TYPE=Debug"}, {}};
  const Files old_folder = with_extra(extra + "install(TARGETS extra DESTINATION lib/toy)\nset_target_properties(toy PROPERTIES INSTALL_RPATH ${CMAKE_INSTALL_PREFIX}/lib/toy)\n");
  c["shared_library_in_old_prefix"] = {old_folder, 1, {"[fixed-prefix] <prefix>/lib", "finds libextra.so.3 only"}, {"library-not-found"}, {}, {}};
  c["shared_library_in_old_prefix_allowed"] = {old_folder, 0, {"[fixed-prefix] <prefix>/lib"}, {"library-not-found", "Findings"}, {"--allow-fixed-prefix"}, {}};
  c["shared_library_not_linked"] = {
      with_extra("add_library(extra SHARED extra.cpp)\ninstall(TARGETS extra)\n"), 1, {"[undefined-symbols] target toy::toy", "is a shared library", "extra()"}, {}, {}, {}};
  c["shared_library_not_linked_below"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(extra SHARED extra.cpp)\ninstall(TARGETS extra EXPORT toyTargets)\ntarget_link_libraries(toy PRIVATE extra)\n" + kInstall + kInstallConfig},
                {"toy.cpp", calls_extra}, {"extra.cpp", "int more();\nint extra() { return more(); }\n"}}),
      1, {"[undefined-symbols] target toy::extra", "more()", "1 finding."}, {"target toy::toy", "Not checked"}, {}, {}};
  // The library of somebody else needs one more, in a folder that only the linker's caller knows.
  c["dependency_of_a_dependency"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(MAKE_DIRECTORY ${EXT}/a ${EXT}/b)\n"
                                           "execute_process(COMMAND ${CMAKE_CXX_COMPILER} -shared -fPIC ${CMAKE_SOURCE_DIR}/in.cpp -o ${EXT}/b/libin.so)\n"
                                           "execute_process(COMMAND ${CMAKE_CXX_COMPILER} -shared -fPIC ${CMAKE_SOURCE_DIR}/extra.cpp -o ${EXT}/a/libextra.so -L${EXT}/b -lin)\n" +
                                       kStatic + "target_link_libraries(toy PRIVATE ${EXT}/a/libextra.so)\n" + kInstall + kInstallConfig},
                {"toy.cpp", calls_extra}, {"extra.cpp", "int in();\nint extra() { return in(); }\n"}, {"in.cpp", "int in() { return 1; }\n"}}),
      0, {"[machine-path]"}, {"Findings", "undefined-symbols"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};

  // CMake reads these from the source folder, and the small projects are elsewhere.
  const Files needs_dep = toy_with({{"CMakeLists.txt", kHead + "find_package(dep CONFIG REQUIRED)\n" + kStatic + "target_link_libraries(toy PUBLIC dep::dep)\n" + kInstall + kInstallConfig},
                                   {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(dep CONFIG)\n" + kConfig},
                                   {"deps/lib/cmake/dep/depConfig.cmake", "add_library(dep::dep INTERFACE IMPORTED)\n"}});
  c["relative_prefix_path"] = {needs_dep, 0, {"Nothing found"}, {"Not checked"}, {"--", "-DCMAKE_PREFIX_PATH=nothing;deps"}, {}};
  c["relative_package_dir"] = {needs_dep, 0, {"Nothing found"}, {"Not checked"}, {"--", "-Ddep_DIR=deps/lib/cmake/dep"}, {}};
  c["prefix_relative"] = {needs_dep, 0, {}, {}, {}, {}};
  c["prefix_inner_folder"] = {toy(), 0, {}, {}, {}, {}};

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
      1, {"[forgotten-dependency] find_package(toy)", "its targets need base::base. <prefix>/lib/cmake/toy/baseTargets.cmake defines it"}, {"find_dependency"}, {}, {}};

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

  // The finding names it already.
  left["include/toy/toy.h"] = "#pragma once\n#include \"forgotten.h\"\n";
  c["header_left_behind_and_needed"] = {left, 1, {"[missing-header] #include <toy/toy.h>", "<source>/include/toy/forgotten.h"}, {"left-behind"}, {}, {}};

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

  // On this machine, but the package does not say where.
  const std::string outside = "file(WRITE ${EXT}/include/ext.h \"#pragma once\\n\")\n";
  const std::string asks = "#pragma once\n#include <ext.h>\nint toy();\n";
  c["private_dependency_in_header"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + "target_include_directories(toy PRIVATE ${EXT}/include)\n" + kInstall + kInstallConfig}, {"include/toy/toy.h", asks}}),
      1, {"[missing-header] #include <toy/toy.h>", "<prefix>/include/toy/toy.h:2 asks for \"ext.h\"", "ext/include, but"}, {"external-header"},
      {"--", "-DEXT=@SOURCE@/../ext"}, {}};
  c["public_dependency_in_header"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + "target_include_directories(toy PUBLIC ${EXT}/include)\n" + kInstall + kInstallConfig}, {"include/toy/toy.h", asks}}),
      0, {"[machine-path]"}, {"Findings", "external-header"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};
  // Only a test of the library includes the adapter.
  c["adapter_in_a_test"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + "add_executable(try try.cpp)\ntarget_link_libraries(try PRIVATE toy)\ntarget_include_directories(try PRIVATE ${EXT}/include)\n" + kInstall + kInstallConfig},
                {"include/toy/for_ext.h", "#pragma once\n#include <ext.h>\n"}, {"try.cpp", "#include <toy/for_ext.h>\nint main() { return 0; }\n"}}),
      0, {"[external-header] ext.h"}, {"Findings"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};

  c["adapter_in_a_test_library"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + "add_library(try STATIC try.cpp)\ntarget_link_libraries(try PRIVATE toy)\ntarget_include_directories(try PRIVATE ${EXT}/include)\n" + kInstall + kInstallConfig},
                {"include/toy/for_ext.h", "#pragma once\n#include <ext.h>\n"}, {"try.cpp", "#include <toy/for_ext.h>\nint try_it() { return 0; }\n"}}),
      0, {"[external-header] ext.h"}, {"Findings"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};
  // The user has named the folder, so it is no secret of the package.
  c["dependency_in_user_flags"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + kInstall + kInstallConfig}, {"include/toy/toy.h", asks}}),
      0, {"[external-header] ext.h"}, {"Findings"}, {"--", "-DEXT=@SOURCE@/../ext", "-DCMAKE_CXX_FLAGS=-I@SOURCE@/../ext/include"}, {}};
  // The source file includes the public header by way of one that stays at home.
  c["private_dependency_in_unity_build"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + "set(CMAKE_UNITY_BUILD ON)\n" + kStatic + "target_include_directories(toy PRIVATE ${EXT}/include src)\n" + kInstall + kInstallConfig},
                {"include/toy/toy.h", asks}, {"src/all.h", "#include <toy/toy.h>\n"}, {"toy.cpp", "#include <all.h>\nint toy() { return 1; }\n"}}),
      1, {"[missing-header] #include <toy/toy.h>", "ext/include, but"}, {"external-header"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};

  c["both_builds_fail"] = {
      toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic, "STATIC ", "") + "target_link_libraries(toy INTERFACE rsnope)\n" + kInstall + kInstallConfig}}),
      1, {"== shared build ==", "[library-not-found]"}, {"same-build"}, {"--shared-and-static"}, {}};

  c["external_header"] = {
      toy_with({{"include/toy/gpu.h", "#include <no_such_gpu.h>\n"}}),
      0, {"Not checked", "[external-header] no_such_gpu.h", "1 thing not checked"}, {"Findings"}, {}, {}};

  c["absolute_destination"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                       "install(FILES toy.cpp DESTINATION ${CMAKE_SOURCE_DIR}/outside)\n"}}),
      2, {"nothing was installed", "<source>/outside"}, {}, {}, {}};

  // Nothing may be written to the folder OUT, and nothing at all installed.
  {
  const std::string first = kHead + "file(RELATIVE_PATH up \"${CMAKE_INSTALL_PREFIX}/etc\" \"${OUT}\")\n", rest = kStatic + kInstall + kInstallConfig;
  const std::vector<std::string> to_out{"--", "-DOUT=@SOURCE@/../escaped"};
  auto refused = [&](const std::string& rule, const std::string& message, const Files& more = {}) {
    Files files = toy_with(more);
    files["CMakeLists.txt"] = first + rule + rest;
    return Case{files, 2, {"nothing was installed", message}, {"built a consumer"}, to_out, [](const fs::path& src) { return !fs::exists(src.parent_path() / "escaped"); }};
  };
  c["rename_leaves_prefix"] = refused("file(MAKE_DIRECTORY \"${CMAKE_INSTALL_PREFIX}/etc\")\ninstall(FILES toy.cpp DESTINATION etc RENAME \"${up}/toy.cpp\")\n", "${CMAKE_INSTALL_PREFIX}/etc/../");
  c["code_changes_prefix"] = refused("install(CODE \"set(CMAKE_INSTALL_PREFIX \\\"${OUT}\\\")\")\n", "set(CMAKE_INSTALL_PREFIX ");
  c["code_sets_destdir"] = refused("install(CODE \"set(ENV{DESTDIR} \\\"${OUT}\\\")\")\n", "set(ENV{DESTDIR} ");
  c["script_changes_prefix"] = refused("install(CODE \"set(OUT \\\"${OUT}\\\")\")\ninstall(SCRIPT more.cmake)\n", "string(APPEND CMAKE_INSTALL_PREFIX ",
                                       {{"more.cmake", "string(APPEND CMAKE_INSTALL_PREFIX \"/../../../../../..${OUT}\")\n"}});
  c["script_includes_change"] = refused("install(CODE \"set(OUT \\\"${OUT}\\\")\")\ninstall(SCRIPT more.cmake)\n", "set(ENV{DESTDIR} ",
                                        {{"more.cmake", "include(\"${CMAKE_CURRENT_LIST_DIR}/inner.cmake\")\n"}, {"inner.cmake", "set(ENV{DESTDIR} \"${OUT}\")\n"}});
  // Links are made while CMake configures. Another rule installs a file through one.
  auto linked = [&](const std::string& make, const std::string& rule) {
    return toy_with({{"CMakeLists.txt", kHead + "file(MAKE_DIRECTORY \"${CMAKE_BINARY_DIR}/tree/inner\")\n" + make + "install(DIRECTORY ${CMAKE_BINARY_DIR}/tree/ DESTINATION share)\n" + rule + rest}});
  };
  const std::string to_user = "file(CREATE_LINK \"${OUT}\" \"${CMAKE_BINARY_DIR}/tree/inner/away\" SYMBOLIC)\n";
  auto stays_empty = [](const fs::path& src) { return !fs::exists(src.parent_path() / "precious/toy.cpp") && !fs::exists(src.parent_path() / "precious/more"); };
  const std::vector<std::string> to_folder{"--", "-DOUT=@SOURCE@/../precious"};
  Files one = linked(to_user, "install(FILES toy.cpp DESTINATION share/inner/away)\n"), two = linked(to_user, "install(DIRECTORY more DESTINATION share/inner/away)\n"),
        three = linked(to_user + "file(CREATE_LINK inner/away \"${CMAKE_BINARY_DIR}/tree/short\" SYMBOLIC)\n", "install(FILES toy.cpp DESTINATION share/short)\n"), harmless = linked(to_user + "file(CREATE_LINK inner \"${CMAKE_BINARY_DIR}/tree/short\" SYMBOLIC)\n", "install(FILES toy.cpp DESTINATION share/short)\n");
  for (Files* f : {&one, &two, &three, &harmless}) (*f)["../precious/file.txt"] = "keep me\n";
  two["more/f.txt"] = "\n";
  c["install_through_link"] = {one, 2, {"nothing was installed", "through a symbolic link to"}, {}, to_folder, stays_empty};
  c["install_folder_through_link"] = {two, 2, {"nothing was installed", "through a symbolic link to"}, {}, to_folder, stays_empty};
  c["install_through_two_links"] = {three, 2, {"nothing was installed", "through a symbolic link to"}, {}, to_folder, stays_empty};
  c["healthy_link_in_prefix"] = {harmless, 0, {"Nothing found in 1 target."}, {"Findings"}, to_folder, stays_empty};
  }
  // Rules and scripts that stay in the prefix.
  c["healthy_rename_and_scripts"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + "install(FILES Config.in DESTINATION lib/cmake/other RENAME ../toy/toyConfig.cmake)\n"
                                       "install(CODE \"message(STATUS \\\"to \\$ENV{DESTDIR}\\${CMAKE_INSTALL_PREFIX}\\\")\\nif(NOT DEFINED CMAKE_INSTALL_PREFIX)\\n  set(CMAKE_INSTALL_PREFIX /nowhere)\\nendif()\")\n"
                                       "install(SCRIPT more.cmake)\n"},
                {"Config.in", kConfig},
                {"more.cmake", "get_filename_component(CMAKE_INSTALL_PREFIX \"${CMAKE_INSTALL_PREFIX}\" ABSOLUTE)\nunset(ENV{DESTDIR})\ncmake_path(GET CMAKE_INSTALL_PREFIX FILENAME last)\n"}}),
      0, {"Nothing found in 1 target."}, {"Findings"}, {}, {}};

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

  // The library was built with version 1.0, and its package asks for 2.0.
  Files asks_more = with_dep;
  asks_more["CMakeLists.txt"] = kHead + "find_package(Dep REQUIRED)\n" + kStatic + kInstall + kInstallConfig;
  c["package_asks_for_newer_version"] = {asks_more, 1, {"[package-broken] find_package(toy)", "was built with another version of Dep"}, {"Not checked\n  [dependency"},
                                         {"--", "-DCMAKE_PREFIX_PATH=@SOURCE@/deps"}, {}};

  // Find modules word a wrong version in another way.
  c["module_dependency_too_old"] = {
      toy_with({{"cmake/FindOld.cmake", "include(FindPackageHandleStandardArgs)\nset(Old_LIBRARY m)\nset(Old_VERSION 1.0)\n"
                                        "find_package_handle_standard_args(Old REQUIRED_VARS Old_LIBRARY VERSION_VAR Old_VERSION)\n"},
                {"toyConfig.cmake", "list(APPEND CMAKE_MODULE_PATH \"${CMAKE_CURRENT_LIST_DIR}\")\n"
                                    "include(CMakeFindDependencyMacro)\nfind_dependency(Old 2.0)\n" + kConfig},
                {"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "install(FILES cmake/FindOld.cmake DESTINATION lib/cmake/toy)\n"}}),
      2, {"[dependency-not-here]", "asks for package Old,"}, {"Findings", "Old:,"}, {}, {}};

  // A # in a string starts no comment.
  c["path_behind_a_hash"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", kConfig + "set(toy_DATA \"#1\" \"@CMAKE_BINARY_DIR@/data\")\n"}}),
      1, {"[leaked-path] <prefix>/lib/cmake/toy/toyConfig.cmake:2"}, {}, {}, {}};

  // Consumers compile the module file themselves, so they need its headers.
  const std::string with_module_file = kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PRIVATE include)\n"
                                       "install(TARGETS toy EXPORT toyTargets)\ninstall(FILES modules/toy.cppm DESTINATION lib/toy/modules)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig;
  c["module_needs_missing_header"] = {
      toy_with({{"CMakeLists.txt", with_module_file},
                {"modules/toy.cppm", "module;\n#include <vector>\n#include \"setup.h\"\nexport module toy;\n"},
                {"modules/setup.h", "#define SETUP 1\n"}}),
      1, {"[missing-header] <prefix>/lib/toy/modules/toy.cppm", "toy.cppm:3 asks for \"setup.h\"", "<source>/modules/setup.h"}, {}, {}, {}};
  c["healthy_module_with_header"] = {
      toy_with({{"CMakeLists.txt", with_module_file + "install(FILES modules/setup.h DESTINATION lib/toy/modules)\n"},
                {"modules/toy.cppm", "module;\n#include <vector>\n#include \"setup.h\"\nexport module toy;\n"},
                {"modules/setup.h", "#define SETUP 1\n"}}),
      0, {"Nothing found"}, {"Not checked", "Notes"}, {}, {}};

  c["healthy_coverage"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-DCMAKE_CXX_FLAGS=--coverage"}, {}};
  c["healthy_coverage_release"] = {toy(), 0, {"Nothing found"}, {}, {"--", "-DCMAKE_CXX_FLAGS_RELEASE=--coverage"}, {}};

  // The folder in the variable has no header in it, so it does not help.
  c["variable_without_headers"] = {
      toy_with({{"CMakeLists.txt", kHead + by_variable + "install(FILES toy.cpp DESTINATION share/toy)\n"},
                {"toyConfig.cmake", kConfig + "set(toy_INCLUDE_DIR \"${CMAKE_CURRENT_LIST_DIR}/../../../share/toy\")\n"}}),
      1, {"[headers-unreachable] <prefix>/include/toy/part.h", "> toy_INCLUDE_DIR is"}, {}, {}, {}};

  // Many config files work out the prefix with a relative path, and a list can
  // name the folder of a dependency too.
  c["variable_with_two_folders"] = {
      toy_with({{"CMakeLists.txt", kHead + by_variable},
                {"toyConfig.cmake", kConfig + "get_filename_component(root \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\n"
                                              "set(toy_INCLUDE_DIRS /no/such/folder \"${root}/include\")\nset(TOY_INCLUDE_DIR \"${root}/include\")\n"}}),
      0, {"[headers-unreachable] toy_INCLUDE_DIRS", "2 installed headers"}, {"Findings", "TOY_INCLUDE_DIR"}, {}, {}};

  Files in_c = toy_with({{"CMakeLists.txt", kHead + "enable_language(C)\n" + replace_all(kStatic, "toy.cpp", "toy.c") +
                                                "target_compile_definitions(toy PRIVATE TOY_SIZE=4)\n" + kInstall + kInstallConfig},
                         {"toy.c", "#include <toy/toy.h>\nint toy(void) { return 1; }\n"},
                         {"include/toy/toy.h", "#pragma once\nstatic int size[TOY_SIZE];\nint toy(void);\n"}});
  c["macro_forgotten_in_c"] = {in_c, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=4"}, {}, {}, {}};

  // Works on the author's machine only, because a file is read from the build folder.
  c["config_reads_build_folder"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(WRITE ${CMAKE_BINARY_DIR}/more.cmake \"set(MORE 1)\\n\")\n"
                                       "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", kConfig + "include(\"@CMAKE_BINARY_DIR@/more.cmake\")\n"}}),
      1, {"[needs-author-tree] package toy", "[leaked-path]", "built a consumer for toy::toy"}, {"NO consumer"}, {}, {}};

  c["folder_outside_the_package"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:${CMAKE_ROOT}/Modules>)\n" + kInstall + kInstallConfig}}),
      0, {"Notes", "[machine-path] target toy::toy", "/Modules"}, {"Findings"}, {}, {}};

  c["components_not_given"] = {components, 2, {"[needs-components] find_package(toy)", "--components"}, {"Findings"}, {}, {}};

  // A misspelled name on the command line is not the fault of the package.
  Files strict = components;
  strict["CMakeLists.txt"] = replace_all(strict["CMakeLists.txt"], "install(FILES toyConfig.cmake ",
                                         "include(CMakePackageConfigHelpers)\n"
                                         "configure_package_config_file(toyConfig.cmake gen/toyConfig.cmake INSTALL_DESTINATION lib/cmake/toy)\n"
                                         "install(FILES ${CMAKE_BINARY_DIR}/gen/toyConfig.cmake ");
  strict["toyConfig.cmake"] = "@PACKAGE_INIT@\nif(NOT toy_FIND_COMPONENTS)\n  set(toy_FIND_COMPONENTS core)\nendif()\n"
                              "if(\"core\" IN_LIST toy_FIND_COMPONENTS)\n  " + kConfig + "  set(toy_core_FOUND 1)\nendif()\n"
                              "if(\"broken\" IN_LIST toy_FIND_COMPONENTS)\n  include(\"${CMAKE_CURRENT_LIST_DIR}/toybrokenTargets.cmake\")\nendif()\n"
                              "check_required_components(toy)\n";
  c["component_named"] = {strict, 0, {"Nothing found in 1 target."}, {"Not checked"}, {"--components", "core"}, {}};
  c["component_unknown"] = {strict, 2, {"[component-not-found] find_package(toy)", "core,nope", "No target could be tried"}, {"Findings"}, {"--components", "core,nope"}, {}};
  c["component_unknown_no_default"] = {
      toy_with({{"toyConfig.cmake", "if(NOT \"core\" IN_LIST toy_FIND_COMPONENTS)\n  set(toy_FOUND 0)\n"
                                    "  set(toy_NOT_FOUND_MESSAGE \"the only component is core\")\n  return()\nendif()\n" + kConfig}}),
      2, {"[component-not-found] find_package(toy)", "the only component is core"}, {"Findings"}, {"--components", "nope"}, {}};
  c["component_broken"] = {strict, 1, {"[package-broken] find_package(toy)", "toybrokenTargets.cmake"}, {}, {"--components", "core,broken"}, {}};
  // The second package knows no components and refuses all of them.
  Files second = strict;
  second["CMakeLists.txt"] += "configure_package_config_file(utilConfig.cmake gen/utilConfig.cmake INSTALL_DESTINATION lib/cmake/util)\n"
                              "install(FILES ${CMAKE_BINARY_DIR}/gen/utilConfig.cmake DESTINATION lib/cmake/util)\n"
                              "add_library(util INTERFACE)\ntarget_include_directories(util INTERFACE $<INSTALL_INTERFACE:include>)\n"
                              "install(TARGETS util EXPORT utilTargets)\ninstall(EXPORT utilTargets NAMESPACE util:: DESTINATION lib/cmake/util)\n";
  second["utilConfig.cmake"] = "@PACKAGE_INIT@\ninclude(\"${CMAKE_CURRENT_LIST_DIR}/utilTargets.cmake\")\ncheck_required_components(util)\n";
  c["package_without_components"] = {second, 0, {"Nothing found in 2 targets."}, {"Not checked"}, {"--components", "core"}, {}};
  c["nobody_knows_components"] = {second, 0, {"Nothing found in 1 target.", "[component-not-found]"}, {"Findings"},
                                  {"--package", "util", "--components", "core"}, {}};

  // The word in the path or in the name of the package has nothing to say.
  c["library_gone_from_components_folder"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                       "install(CODE \"file(GLOB gone \\\"\\${CMAKE_INSTALL_PREFIX}/lib/*toy.*\\\")\nfile(REMOVE \\${gone})\")\n"}}),
      1, {"[package-broken] find_package(toy)"}, {}, {}, {}};
  c["component_never_loaded"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(extra INTERFACE)\ninstall(TARGETS extra EXPORT extraTargets)\n"
                                       "install(EXPORT extraTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstall + kInstallConfig}}),
      0, {"Notes", "[targets-not-included] toy::extra", "extraTargets.cmake"}, {"Findings", "Not checked"}, {}, {}};
  // CMake also says that it did not find an optional package.
  c["optional_dependency_and_error"] = {
      toy_with({{"toyConfig.cmake", "find_package(NoSuchThing)\ninclude(\"${CMAKE_CURRENT_LIST_DIR}/nope.cmake\")\n" + kConfig}}),
      1, {"[package-broken] find_package(toy)", "nope.cmake"}, {"dependency-not-here"}, {}, {}};
  c["dependency_not_here_by_hand"] = {
      toy_with({{"toyConfig.cmake", "find_package(NoSuchThing)\nif(NOT NoSuchThing_FOUND)\n  set(toy_FOUND 0)\n  return()\nendif()\n" + kConfig}}),
      2, {"[dependency-not-here]", "NoSuchThing"}, {"Findings"}, {}, {}};
  // A header can say itself that it is not for users.
  const std::string define = "target_compile_definitions(toy PRIVATE TOY_BUILDING=1)\n";
  c["header_refuses_users"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + define + kInstall + kInstallConfig},
                {"include/toy/inside.h", "#pragma once\n#ifndef TOY_BUILDING\n#error \"only the library itself includes this header\"\n#endif\n"}}),
      0, {"Notes", "[needs-author-flags] #include <toy/inside.h>"}, {"Findings"}, {}, {}};
  c["header_alone_refuses_users"] = {
      toy_with({{"include/toy/inside.h", "#pragma once\n#ifndef TOY_H\n#error \"include toy.h instead\"\n#endif\n"}}),
      0, {"[header-not-standalone] #include <toy/inside.h>", "stops with its own #error"}, {"Findings"}, {"--headers"}, {}};
  c["header_asks_for_macro"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + define + kInstall + kInstallConfig},
                {"include/toy/inside.h", "#pragma once\n#ifndef TOY_BUILDING\n#error \"TOY_BUILDING is not defined\"\n#endif\n"}}),
      1, {"[needs-author-flags] #include <toy/inside.h>", "-DTOY_BUILDING=1"}, {}, {}, {}};

  // Several configurations in one build folder, and only one of them counts.
  const std::vector<std::string> multi{"-G", "Ninja Multi-Config"};
  auto debug = multi;
  debug.insert(debug.end(), {"--", "-DCMAKE_BUILD_TYPE=Debug"});
  Files per_config = toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy PRIVATE $<$<CONFIG:Release>:TOY_SIZE=4> $<$<CONFIG:Debug>:TOY_SIZE=8>)\n" +
                                                      kInstall + kInstallConfig},
                               {"include/toy/toy.h", "#pragma once\nstruct Toy { int x[TOY_SIZE]; };\nint toy();\n"}});
  c["configs_macro_forgotten"] = {per_config, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=4,"}, {}, multi, {}};
  c["configs_macro_forgotten_debug"] = {per_config, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=8,"}, {}, debug, {}};
  per_config["CMakeLists.txt"] = replace_all(per_config["CMakeLists.txt"], "PRIVATE $", "PUBLIC $");
  c["healthy_configs"] = {per_config, 0, {"Nothing found"}, {"Not checked", "Notes"}, multi, {}};
  c["healthy_configs_debug"] = {per_config, 0, {"Nothing found"}, {"Not checked", "Notes"}, debug, {}};
  c["healthy_own_config"] = {toy(), 0, {"Nothing found"}, {}, {"-G", "Ninja Multi-Config", "--", "-DCMAKE_CONFIGURATION_TYPES=Profile", "-DCMAKE_BUILD_TYPE=Profile"}, {}};
  c["configs_header_missing"] = {
      toy_with({{"CMakeLists.txt", kHead + "file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/$<CONFIG>/toy/version.h CONTENT \"#pragma once\\n\")\n" + kStatic +
                                       "target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/$<CONFIG>>)\n" + kInstall + kInstallConfig},
                {"include/toy/part.h", "#pragma once\n#include <toy/version.h>\n"}}),
      1, {"[missing-header]", "<build>/Release/toy/version.h"}, {"<build>/Debug"}, multi, {}};

  // Only one configuration is installed here, and nobody asks for the others.
  c["healthy_folder_per_config"] = {
      toy_with({{"CMakeLists.txt", replace_all(replace_all(kHead + kStatic + kInstall + kInstallConfig, "INSTALL_INTERFACE:include", "INSTALL_INTERFACE:include/$<CONFIG>"),
                                               "DESTINATION include)", "DESTINATION include/$<CONFIG>)")}}),
      0, {"Nothing found"}, {"Not checked", "Notes"}, multi, {}};

  c["package_without_targets"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PRIVATE include)\ninstall(TARGETS toy)\n"
                                       "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig},
                {"toyConfig.cmake", "set(toy_CMAKE_DIR \"${CMAKE_CURRENT_LIST_DIR}\")\n"}}),
      2, {"[no-targets] package toy", "No target could be tried"}, {"Findings"}, {}, {}};

  c["target_does_not_build"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy INTERFACE main=1)\n" + kInstall + kInstallConfig}}),
      1, {"[target-broken] target toy::toy", "NO consumer builds for toy::toy"}, {}, {}, {}};

  c["target_only_on_request"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(extra INTERFACE)\ninstall(TARGETS extra EXPORT extraTargets)\n"
                                       "install(EXPORT extraTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstall + kInstallConfig},
                {"toyConfig.cmake", kConfig + "if(\"extra\" IN_LIST toy_FIND_COMPONENTS)\n  include(\"${CMAKE_CURRENT_LIST_DIR}/extraTargets.cmake\")\nendif()\n"}}),
      0, {"[targets-not-loaded] toy::extra", "1 thing not checked"}, {"Findings"}, {}, {}};

  c["helper_config_file"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "install(FILES partConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"partConfig.cmake", "if(NOT TARGET toy::toy)\n  message(FATAL_ERROR \"load toy first\")\nendif()\n"}}),
      0, {"[config-file] <prefix>/lib/cmake/toy/partConfig.cmake"}, {"Findings"}, {}, {}};

  c["options"] = {c["missing_header"].files, 1, {"::error title=missing-header::", "[missing-header]"}, {"rsconsumer: building"},
                  {"--quiet", "--jobs", "1", "--timeout", "250", "--package", "toy", "--annotations", "--json", "@SOURCE@/../out.json",
                   "--json", "@SOURCE@/../second.json"},
                  [](const fs::path& src) {
                    const std::string json = read_file(src.parent_path() / "out.json");
                    if (read_file(src.parent_path() / "second.json") != json) return false;  // the action adds one itself
                    return contains(json, "\"exit_code\": 1") && contains(json, "\"kind\": \"missing-header\"") &&
                           contains(json, "\"format\": 1") && contains(json, "\"no_result_because\": null");
                  }};
  Files notes = c["missing_header"].files;
  notes["../out.json"] = "{\n  \"mine\": 1\n}\n";
  c["json_is_of_the_user"] = {notes, 2, {"out.json is there already", "not replaced"}, {"== "}, {"--json", "@SOURCE@/../out.json"},
                              [](const fs::path& src) { return read_file(src.parent_path() / "out.json") == "{\n  \"mine\": 1\n}\n"; }};
  Files at_the_end = toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "file(WRITE \"${OUT}\" \"mine\")\n"}});
  c["json_of_the_user_meanwhile"] = {at_the_end, 2, {"out.json was written by something else"}, {}, {"--json", "@SOURCE@/../out.json", "--", "-DOUT=@SOURCE@/../out.json"},
                                     [](const fs::path& src) { return read_file(src.parent_path() / "out.json") == "mine"; }};
  notes["../out.json"] = "{\n  \"rsconsumer\": \"2.0.0\",\n  \"format\": 1\n}\n";
  c["json_of_an_earlier_run"] = {notes, 1, {"[missing-header]"}, {}, {"--json", "@SOURCE@/../out.json"},
                                 [](const fs::path& src) { return contains(read_file(src.parent_path() / "out.json"), "\"exit_code\": 1"); }};
  c["closed_output"] = {c["missing_header"].files, 1, {}, {}, {}, [](const fs::path& src) {
                          const std::string json = read_file(src.parent_path() / "out.json");
                          return json.starts_with("{\n  \"rsconsumer\"") && json.ends_with("}\n") && contains(json, "missing-header");
                        }};
  c["prefix_pc_files"] = {toy(), 0, {}, {}, {}, {}};
  c["short_timeout"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig +
                                                         "add_custom_target(slow ALL COMMAND ${CMAKE_COMMAND} -E sleep 60)\n"}}),
                        2, {"the library does not build: time limit reached"}, {}, {"--timeout", "15"}, {}};
  // The library is C++ only and builds. That no consumer can be tried is not its fault.
  c["c_compiler_missing"] = {toy(), 2, {"an empty project does not configure"}, {"Findings"}, {"--", "-DCMAKE_C_COMPILER=no-such-compiler"}, {}};
  c["unknown_generator"] = {toy(), 2, {"only the Makefiles, Ninja and Visual Studio generators are supported"}, {}, {"-G", "Xcode"}, {}};
  c["healthy_makefiles"] = {toy(), 0, {"Nothing found"}, {}, {"-G", "Unix Makefiles"}, {}};
  c["keep"] = {toy(), 0, {"Nothing found", "kept "}, {}, {"--keep"}, {}};

  // The reader of the output goes away while the library is built.
  // Programs with the names of those that rsConsumer starts, in the folder where it is started.
  c["programs_in_current_folder"] = {toy(), 0, {"Nothing found in 1 target."}, {}, {"--headers"}, [](const fs::path& src) { return !fs::exists(src / "planted.txt"); }};
  // GitHub takes a line for a command if it starts with two colons or has ##[ in it.
  const std::string odd_text = "message(FATAL_ERROR \"one\\n::error::two\\n ##[error]three\\r::error::four\")\n";
  Files stops = toy();
  stops["CMakeLists.txt"] += odd_text;
  c["odd_text_configure"] = {stops, 2, {"::error title=rsConsumer has no result::", "three"}, {"\n    ::", "\r::", "\n::error::", "##["}, {"--annotations"}, {}};
  c["odd_text_package"] = {toy_with({{"toyConfig.cmake", odd_text}}), 1, {"::error title=package-broken::", "three"}, {"\n    ::", "\r::", "\n::error::", "##["}, {"--annotations"}, {}};
  // The project asks CMake to write its build folder down in the home folder.
  Files registered = toy_with({{"../home/.cmake/packages/other/1", "/somewhere/else\n"}});
  registered["CMakeLists.txt"] += "cmake_policy(SET CMP0090 NEW)\nset(CMAKE_EXPORT_PACKAGE_REGISTRY ON)\nexport(PACKAGE toy)\n"
                                  "file(GLOB entries \"$ENV{HOME}/.cmake/packages/toy/*\")\nif(NOT entries)\n  message(FATAL_ERROR \"no entry\")\nendif()\n";
  c["package_registry"] = {registered, 0, {"Nothing found in 1 target."}, {}, {}, [](const fs::path& src) {
    const fs::path packages = src.parent_path() / "home/.cmake/packages";
    return !fs::exists(packages / "toy") && read_file(packages / "other/1") == "/somewhere/else\n";
  }};
  // The same on Windows, where the entry is in the registry of the system.
  c["package_registry_windows"] = {toy_with({{"CMakeLists.txt", toy()["CMakeLists.txt"] + "cmake_policy(SET CMP0090 NEW)\nset(CMAKE_EXPORT_PACKAGE_REGISTRY ON)\nexport(PACKAGE rsconsumer_case)\n"
                                  "execute_process(COMMAND reg query HKCU\\\\Software\\\\Kitware\\\\CMake\\\\Packages\\\\rsconsumer_case COMMAND_ERROR_IS_FATAL ANY)\n"}}), 0, {"Nothing found in 1 target."}, {}, {},
                                   [](const fs::path& src) { return run({"reg", "query", "HKCU\\Software\\Kitware\\CMake\\Packages\\rsconsumer_case"}, src, 60).code == 1; }};
  // The temporary folder has a link to a folder of the user when it is removed.
  // The build also leaves a folder there that cannot be written to.
  Files link_outside = toy_with({{"../precious/file.txt", "keep me\n"}});
  link_outside["CMakeLists.txt"] += "file(MAKE_DIRECTORY \"${CMAKE_BINARY_DIR}/locked\")\nfile(TO_NATIVE_PATH \"${CMAKE_BINARY_DIR}/link\" link)\nfile(TO_NATIVE_PATH \"${OUTSIDE}\" outside)\n"
                                    "if(CMAKE_HOST_WIN32)\n  execute_process(COMMAND cmd /c mklink /J \"${link}\" \"${outside}\" COMMAND_ERROR_IS_FATAL ANY)\n"
                                    "else()\n  file(CREATE_LINK \"${OUTSIDE}\" \"${CMAKE_BINARY_DIR}/link\" SYMBOLIC)\n"
                                    "  file(CREATE_LINK \"${OUTSIDE}/file.txt\" \"${CMAKE_BINARY_DIR}/locked/file.txt\" SYMBOLIC)\n"
                                    "  execute_process(COMMAND chmod a-w \"${CMAKE_BINARY_DIR}/locked\" COMMAND_ERROR_IS_FATAL ANY)\nendif()\n";
  c["link_to_a_folder_of_the_user"] = {link_outside, 0, {"Nothing found in 1 target."}, {"could not remove"}, {"--", "-DOUTSIDE=@SOURCE@/../precious"}, [](const fs::path& src) {
    const fs::path file = src.parent_path() / "precious/file.txt";
    return read_file(file) == "keep me\n" && (fs::status(file).permissions() & fs::perms::owner_write) == fs::perms::none;
  }};
  // Git keeps a socket in .git while it watches the files.
  Files odd_files = toy();
  odd_files["CMakeLists.txt"] += "if(EXISTS \"${CMAKE_SOURCE_DIR}/.git/pipe\")\n  message(FATAL_ERROR \"copied\")\nendif()\n";
  c["source_with_a_pipe"] = {odd_files, 0, {"Nothing found in 1 target."}, {}, {}, {}};
  c["closed_pipe"] = {toy(), 0, {}, {}, {}, {}};

  c["prefix_with_space"] = {toy(), 0, {"Nothing found"}, {}, {}, {}};
  // CMake reads [1] as a pattern, and that is not the fault of the package.
  // A file that the compiler reads first. The build writes the first one to a
  // folder of the user, and its copy has to stay in the temporary folder.
  auto read_first = [&](const std::string& folder, const std::string& name) {
    return toy_with({{"CMakeLists.txt", kHead + "file(WRITE \"" + folder + "/first.h\" \"// ${CMAKE_SOURCE_DIR}\\n#define TOY_INT int\\n\")\n" + kStatic +
                                            "target_include_directories(toy PRIVATE ${CMAKE_BINARY_DIR}/gen)\nif(MSVC)\n  target_compile_options(toy PRIVATE \"/FI" + name + "\")\nelse()\n"
                                            "  target_compile_options(toy PRIVATE -include \"" + name + "\")\nendif()\n" + kInstall + kInstallConfig},
                     {"include/toy/toy.h", "#pragma once\n#include \"part.h\"\nTOY_INT toy();\n"}});
  };
  c["file_read_first_outside"] = {read_first("${OUT}", "${OUT}/first.h"), 0, {"[needs-author-flags] #include <toy/toy.h>", "/written/first.h, which the author's build uses"}, {"Findings", "<work>"},
                                  {"--", "-DOUT=@SOURCE@/../written"}, [](const fs::path& src) {
    size_t copies = 0;
    for (const auto& p : list_files(src.parent_path())) copies += p.filename() == "first.h";
    return copies == 1;
  }};
  c["file_read_first_by_name"] = {read_first("${CMAKE_BINARY_DIR}/gen", "first.h"), 0, {"[needs-author-flags] #include <toy/toy.h>", "<build>/gen/first.h"}, {"Findings"}, {}, {}};
  // No file system takes a name of this length.
  c["healthy_long_name"] = {toy_with({{"toyConfig.cmake", "set(toy_INCLUDE_DIR \"${CMAKE_CURRENT_LIST_DIR}/" + std::string(300, 'x') + "\")\n" + kConfig}}), 0, {"Nothing found in 1 target."}, {"Findings"}, {}, {}};

  c["odd_temp_folder"] = {toy(), 2, {"the temporary folder", "Set TMPDIR"}, {"Findings"}, {}, {}};
  // Letters outside of ASCII.
  c["healthy_letters"] = {toy(), 0, {"Nothing found"}, {"Not checked", "Notes"}, {}, {}};
  c["letters_missing_header"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/toy.h DESTINATION include/toy)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig}}),
      1, {"[missing-header] #include <toy/toy.h>", "<source>/include/toy/part.h"}, {}, {}, {}};

  c["source_untouched"] = {toy(), 0, {"Nothing found"}, {}, {}, [](const fs::path& src) {
                             return list_files(src).size() == toy().size();
                           }};

  c["prefix_mode"] = {toy(), 0, {}, {}, {}, {}};
  // Debug and Release beside each other in one prefix.
  c["prefix_two_builds"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + "set_target_properties(toy PROPERTIES DEBUG_POSTFIX d)\n" + kInstall + kInstallConfig}}),
                            0, {}, {}, {}, {}};
  // find_package loads only one of them.
  c["prefix_two_versions"] = {toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, "lib/cmake/toy", "lib/cmake/toy-$ENV{TOY_VERSION}")}}),
                              0, {}, {}, {}, {}};
  // The files know the prefix by the name of a symbolic link.
  c["prefix_by_link"] = {toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, "INSTALL_INTERFACE:include",
                                                                 "INSTALL_INTERFACE:${CMAKE_INSTALL_PREFIX}/include")}}),
                         0, {}, {}, {}, {}};

  // The headers have an open() and an operator too, but not those of dep.
  const std::string with_private_dep = kHead + "add_library(dep STATIC dep.cpp)\n" + kStatic +
                               "target_link_libraries(toy PRIVATE $<BUILD_INTERFACE:dep>)\n" + kInstall + kInstallConfig;
  c["private_library_with_namesakes"] = {
      toy_with({{"CMakeLists.txt", with_private_dep},
                {"dep.cpp", "namespace dep {\nstruct A { int x; };\nbool open(int x) { return x > 0; }\nbool operator<=(const A& a, const A& b) { return a.x <= b.x; }\n}\n"},
                {"include/toy/toy.h", "#pragma once\nnamespace toy {\nstruct B { int x; };\ninline bool operator<(const B& a, const B& b) { return a.x < b.x; }\nbool open();\n}\n"},
                {"toy.cpp", "#include <toy/toy.h>\nnamespace dep {\nstruct A { int x; };\nbool open(int);\nbool operator<=(const A&, const A&);\n}\n"
                            "bool toy::open() { return dep::open(1) && dep::A{1} <= dep::A{2}; }\n"}}),
      1, {"[undefined-symbols] target toy::toy", "uses 2 symbols neither"}, {"Notes"}, {}, {}};

  // GCC adds [abi:cxx11] to the first name, the package gives the namespace,
  // and the operator is written with spaces.
  c["hooks_with_odd_names"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy PUBLIC TOY_NAMESPACE=acme)\n" + kInstall + kInstallConfig},
                {"include/toy/toy.h", "#pragma once\n#include <string>\nnamespace TOY_NAMESPACE {\nstruct A { int x; };\nstd::string user_name();\n"
                                      "bool operator < (const A&, const A&);\nint run();\n}\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint TOY_NAMESPACE::run() { return A{1} < A{2} ? 1 : static_cast<int>(user_name().size()); }\n"}}),
      0, {"Notes", "expects the program to define", "user_name", "operator<"}, {"Findings"}, {}, {}};

  // core needs something from top, which reaches core only by way of mid.
  c["split_library_in_three"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(core STATIC core.cpp)\nadd_library(mid STATIC mid.cpp)\nadd_library(top STATIC toy.cpp)\n"
                                           "target_link_libraries(mid PUBLIC core)\ntarget_link_libraries(top PUBLIC mid)\n"
                                           "target_include_directories(core PUBLIC $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\n"
                                           "install(TARGETS core mid top EXPORT toyTargets)\n" + kInstall + kInstallConfig},
                {"core.cpp", "int from_top();\nint core() { return from_top(); }\n"},
                {"mid.cpp", "int core();\nint mid() { return core(); }\n"},
                {"toy.cpp", "#include <toy/toy.h>\nint mid();\nint from_top() { return 1; }\nint toy() { return mid(); }\n"}}),
      0, {"Notes", "works together with toy::mid, toy::top, which link to it"}, {"Findings"}, {}, {}};

  // Nobody calls toy(), and the optimizer sees that.
  c["private_library_forgotten_lto"] = c["private_library_forgotten"];
  c["private_library_forgotten_lto"].args = {"--", "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON"};

  const Files more = {{"include/toy/a.h", "#pragma once\n"}, {"include/toy/b.h", "#pragma once\n"}, {"include/toy/score.h", "#pragma once\n"}};
  const std::string some_headers = "install(FILES include/toy/toy.h include/toy/part.h include/toy/a.h include/toy/b.h include/toy/score.h DESTINATION include/toy)\n"
                                   "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig;
  auto with_more = [&](const Files& changes) {
    Files f = toy_with(more);
    for (const auto& [name, text] : changes) f[name] = text;
    return f;
  };
  // CMake mentions score.h, which is another header.
  c["documented_header_in_longer_name"] = {
      with_more({{"CMakeLists.txt", kHead + kStatic + some_headers},
                 {"include/toy/core.h", "#pragma once\nint core;\n"},
                 {"README.md", "```cpp\n# include <toy/core.h>\n```\n"}}),
      1, {"[documented-header] #include <toy/core.h>", "No CMake file mentions it."}, {}, {}, {}};

  c["documented_headers_of_options"] = {
      with_more({{"CMakeLists.txt", kHead + "option(TOY_NET \"\" OFF)\n" + kStatic +
                                        "set(names toy part a b score)\nif(TOY_NET)\n  list(APPEND names net)\n  install(DIRECTORY include/toy/udp DESTINATION include/toy)\nendif()\n"
                                        "foreach(name IN LISTS names)\n  install(FILES include/toy/${name}.h DESTINATION include/toy)\nendforeach()\n"
                                        "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                 {"include/toy/net.h", "#pragma once\nint net;\n"},
                 {"include/toy/udp/socket.h", "#pragma once\nint udp;\n"},
                 {"README.md", "```cpp\n#include <toy/net.h>\n#include <toy/udp/socket.h>\n```\n"}}),
      0, {"Notes", "[documented-header] #include <toy/net.h>", "[documented-header] #include <toy/udp/socket.h>"}, {"Findings"}, {}, {}};

  // The README asks for <toy/toy.h>, and consumers get <toy.h>.
  c["documented_header_at_another_path"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "install(DIRECTORY include/toy/ DESTINATION include)\n"
                                       "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig},
                {"README.md", "`#include <toy/toy.h>`\n"}}),
      0, {"Notes", "[documented-header] #include <toy/toy.h>", "installed as <prefix>/include/toy.h"}, {"Findings"}, {}, {}};

  c["header_renamed"] = {
      with_more({{"CMakeLists.txt", kHead + kStatic + "install(FILES include/toy/config_linux.h DESTINATION include/toy RENAME config.h)\n" + some_headers},
                 {"include/toy/config_linux.h", "#pragma once\n#define TOY_LINUX 1\n"}}),
      0, {"Nothing found"}, {"Notes"}, {}, {}};

  // The config file asks if it is in the build folder. The other paths are in
  // a message and in a comment.
  c["paths_that_do_no_harm"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\nconfigure_file(toy.pc.in toy.pc @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"
                                       "install(FILES ${CMAKE_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)\n"},
                {"toyConfig.cmake.in", "if(\"${CMAKE_CURRENT_LIST_DIR}\" STREQUAL\n    \"@CMAKE_BINARY_DIR@\")\n  set(TOY_DATA \"@CMAKE_SOURCE_DIR@/data\")\nendif()\n"
                                       "message(STATUS \"made from @CMAKE_SOURCE_DIR@\")\n" + kConfig},
                {"toy.pc.in", "Name: toy\nDescription: a toy\nVersion: 1\nLibs: -ltoy # @CMAKE_BINARY_DIR@\n"}}),
      0, {"Notes", "in a condition or a message", "a part that find_package skipped here", "toy.pc"}, {"Findings"}, {}, {}};

  // Not only headers have #include lines.
  c["include_leak_in_other_files"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(body.ipp.in body.ipp @ONLY)\nconfigure_file(toy.cppm.in toy.cppm @ONLY)\n" + kStatic +
                                       "install(FILES ${CMAKE_BINARY_DIR}/body.ipp DESTINATION include/toy)\n"
                                       "install(FILES ${CMAKE_BINARY_DIR}/toy.cppm DESTINATION lib/toy/modules)\n" + kInstall + kInstallConfig},
                {"body.ipp.in", "#include \"@CMAKE_SOURCE_DIR@/setup.h\"\n"},
                {"toy.cppm.in", "module;\n#include \"@CMAKE_SOURCE_DIR@/setup.h\"\nexport module toy;\n"},
                {"setup.h", "#define SETUP 1\n"}}),
      1, {"[leaked-path] <prefix>/include/toy/body.ipp:1", "[leaked-path] <prefix>/lib/toy/modules/toy.cppm:2"}, {}, {}, {}};

  // The module is in a .cpp file, and that is all that was installed.
  c["module_in_cpp_file"] = {
      toy_with({{"CMakeLists.txt", replace_all(with_module_file, "toy.cppm", "toy.cpp")},
                {"modules/toy.cpp", "module;\n#include \"setup.h\"\nexport module toy;\n"},
                {"modules/setup.h", "#define SETUP 1\n"}}),
      1, {"[missing-header] <prefix>/lib/toy/modules/toy.cpp", "<source>/modules/setup.h"}, {"no-headers"}, {}, {}};

  // Consumers compile the module files of these.
  const std::string with_file_set =
      replace_all(kHead, "3.20", "3.28") + "add_library(toy STATIC toy.cpp)\ntarget_compile_features(toy PUBLIC cxx_std_20)\n"
      "target_include_directories(toy PRIVATE include src)\ntarget_sources(toy PUBLIC FILE_SET CXX_MODULES BASE_DIRS modules FILES modules/toy.cppm modules/part.cppm)\n"
      "install(TARGETS toy EXPORT toyTargets FILE_SET CXX_MODULES DESTINATION lib/toy/modules)\n"
      "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy CXX_MODULES_DIRECTORY modules)\n" + kInstallConfig;
  const Files file_set = {{"CMakeLists.txt", with_file_set},
                          {"modules/toy.cppm", "export module toy;\nexport import :part;\n"},
                          {"modules/part.cppm", "export module toy:part;\nexport int answer() { return 42; }\n"}};
  c["healthy_module_file_set"] = {toy_with(file_set), 0, {"built a consumer for toy::toy", "a private include folder of a C++20 module"}, {"Findings", "Not checked"}, {"-G", "Ninja"}, {}};
  c["module_file_set_needs_missing_header"] = {toy_with(file_set), 1, {"[missing-header] <prefix>/lib/toy/modules/part.cppm", "asks for \"setup.h\"", "<source>/modules/setup.h"}, {"target-broken"}, {"-G", "Ninja"}, {}};
  c["module_file_set_needs_missing_header"].files["modules/part.cppm"] = "module;\n#include \"setup.h\"\nexport module toy:part;\nexport int answer() { return SETUP; }\n";
  c["module_file_set_needs_missing_header"].files["modules/setup.h"] = "#define SETUP 1\n";

  // Every target has a folder and a macro of its own.
  Files six = toy_with({{"include/toy/toy.h", ""}, {"include/toy/part.h", ""}});
  six["CMakeLists.txt"] = kHead;
  std::string six_targets;
  for (std::string n : {"a", "b", "c", "d", "e", "f"}) {
    six_targets += " " + n;
    six["CMakeLists.txt"] += "add_library(" + n + " STATIC " + n + ".cpp)\ntarget_compile_definitions(" + n + " PRIVATE SIZE_" + n + "=4)\n"
                             "target_include_directories(" + n + " PUBLIC $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/inc/" + n + "> $<INSTALL_INTERFACE:include/" + n + ">)\n";
    six[n + ".cpp"] = "#include <" + n + ".h>\nint " + n + "() { return 1; }\n";
    six["inc/" + n + "/" + n + ".h"] = "#pragma once\n#include <part_" + n + ".h>\nstruct S" + n + " { int x[SIZE_" + n + "]; };\n";
    six["inc/" + n + "/part_" + n + ".h"] = "#pragma once\n";
  }
  six["CMakeLists.txt"] += "install(TARGETS" + six_targets + " EXPORT toyTargets)\ninstall(DIRECTORY inc/ DESTINATION include)\n"
                           "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig;
  c["macros_of_six_targets"] = {six, 1, {"compiles with -DSIZE_a=4", "compiles with -DSIZE_f=4", "6 findings."}, {}, {}, {}};

  c["precompiled_header_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_precompile_headers(toy PRIVATE src/pch.h)\n" + kInstall + kInstallConfig},
                {"src/pch.h", "#include \"base.h\"\n"},
                {"src/base.h", "#include <string>\n"},
                {"include/toy/toy.h", "#pragma once\nstd::string toy();\n"},
                {"toy.cpp", "#include <toy/toy.h>\nstd::string toy() { return \"x\"; }\n"}}),
      0, {"Notes", "[needs-author-flags] #include <toy/toy.h>", "only after the precompiled header"}, {"Findings"}, {}, {}};

  // toy.h includes part.h, and the macro is what both of them lack.
  c["headers_alone_lack_a_macro"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy PRIVATE TOY_SIZE=4)\n" + kInstall + kInstallConfig},
                {"include/toy/part.h", "#pragma once\nstruct Part { int size[TOY_SIZE]; };\n"}}),
      1, {"[needs-author-flags]", "1 finding."}, {"header-not-standalone"}, {"--headers"}, {}};

  c["old_prefix_in_config"] = {
      toy_with({{"CMakeLists.txt", kHead + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\n" + kStatic + kInstall +
                                       "install(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake.in", "# made for @CMAKE_INSTALL_PREFIX@\nset(TOY_LIBRARY_DIRS \"@CMAKE_INSTALL_PREFIX@/lib\")\n" + kConfig}}),
      0, {"Notes", "[fixed-prefix] <prefix>/lib/cmake/toy/toyConfig.cmake", "> set(TOY_LIBRARY_DIRS \"<old prefix>/lib\")"}, {"Findings", "made for"}, {}, {}};

  // CMake has a FindThreads.cmake too, and Third is not always needed.
  c["find_modules_not_installed"] = {
      toy_with({{"CMakeLists.txt", kHead + "list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)\nfind_package(Odd REQUIRED)\nfind_package(Even REQUIRED)\n" + kStatic +
                                       kInstall + kInstallConfig},
                {"cmake/FindOdd.cmake", "set(Odd_FOUND 1)\n"},
                {"cmake/FindEven.cmake", "set(Even_FOUND 1)\n"},
                {"cmake/FindThird.cmake", "set(Third_FOUND 1)\n"},
                {"cmake/FindThreads.cmake", "set(Threads_FOUND 1)\n"},
                {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\nfind_dependency(Odd)\nfind_dependency(Even)\n"
                                    "if(TOY_THIRD)\n  find_dependency(Third)\nendif()\n" + kConfig}}),
      1, {"cmake/FindOdd.cmake", "cmake/FindEven.cmake", "2 findings."}, {"cmake/FindThird.cmake", "cmake/FindThreads.cmake"}, {}, {}};
  c["find_module_not_installed_quiet"] = c["find_module_not_installed"];
  c["find_module_not_installed_quiet"].files["toyConfig.cmake"] =
      "find_package(Odd QUIET)\nif(NOT Odd_FOUND)\n  set(toy_FOUND FALSE)\n  set(toy_NOT_FOUND_MESSAGE \"install it first\")\n  return()\nendif()\n" + kConfig;
  c["find_module_without_path"] = {with_module, 1, {"[package-broken]", "installed as <prefix>/lib/cmake/toy/FindOdd.cmake", "CMAKE_MODULE_PATH"}, {"dependency-not-here"}, {}, {}};
  c["find_module_without_path"].files["CMakeLists.txt"] += "install(FILES cmake/FindOdd.cmake DESTINATION lib/cmake/toy)\n";

  // The package can do without Odd. It gives up for another reason.
  c["component_unknown_and_optional_module"] = {with_module, 2, {"[component-not-found]"}, {"find-module-not-installed", "Findings"}, {"--components", "nope"}, {}};
  c["component_unknown_and_optional_module"].files["toyConfig.cmake"] =
      "find_package(Odd QUIET)\nforeach(part IN LISTS toy_FIND_COMPONENTS)\n  set(toy_FOUND FALSE)\n  set(toy_NOT_FOUND_MESSAGE \"unknown component ${part}\")\nendforeach()\n" + kConfig;
  // toy::net is for a component. Its exported file is loaded only on request.
  const std::string net = "add_library(net STATIC net.cpp)\ntarget_link_libraries(net PUBLIC toy)\n";
  const std::string net_set = "install(TARGETS net EXPORT netTargets)\ninstall(EXPORT netTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstall + kInstallConfig;
  const std::string on_request = kConfig + "if(\"net\" IN_LIST toy_FIND_COMPONENTS)\n  include(\"${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake\")\nendif()\n";
  const std::string net_source = "#include <toy/net.h>\nint net() { return 3; }\n";
  c["component_with_dependency"] = {
      toy_with({{"CMakeLists.txt", kHead + outside + kStatic + net + "target_include_directories(net PUBLIC ${EXT}/include)\n" + net_set},
                {"toyConfig.cmake", on_request}, {"net.cpp", net_source}, {"include/toy/net.h", "#pragma once\n#include <ext.h>\nint net();\n"}}),
      0, {"[targets-not-loaded] toy::net", "1 thing not checked"}, {"Findings"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};
  const std::string net_uses = "target_compile_definitions(net PUBLIC $<$<COMPILE_LANGUAGE:CXX>:NET_SIZE=3>)\ntarget_include_directories(net PUBLIC $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include/net> $<INSTALL_INTERFACE:include/net>)\n";
  const Files net_headers = {{"net.cpp", net_source}, {"include/net/inner.h", "#pragma once\n"},
                             {"include/toy/net.h", "#pragma once\n#include <inner.h>\nstruct Net { int size[NET_SIZE]; };\nint net();\n"}};
  Files with_net = net_headers;
  with_net.insert({{"CMakeLists.txt", kHead + kStatic + net + net_uses + net_set}, {"toyConfig.cmake", on_request}});
  c["component_with_macro"] = {toy_with(with_net), 0, {"[targets-not-loaded] toy::net", "1 thing not checked"}, {"Findings", "Notes"}, {}, {}};
  c["component_with_macro_named"] = {toy_with(with_net), 0, {"Nothing found in 2 targets."}, {"Not checked"}, {"--components", "net"}, {}};
  with_net["CMakeLists.txt"] = replace_all(with_net["CMakeLists.txt"], "net PUBLIC $<$<COMPILE", "net PRIVATE $<$<COMPILE");
  c["component_forgets_macro"] = {toy_with(with_net), 1, {"[needs-author-flags] #include <toy/net.h>", "-DNET_SIZE=3"}, {"missing-header"}, {}, {}};
  c["component_gives_headers"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PRIVATE include)\ninstall(TARGETS toy EXPORT toyTargets)\n" + net +
                                       "target_include_directories(net PUBLIC $<INSTALL_INTERFACE:include>)\n" + net_set},
                {"toyConfig.cmake", on_request}, {"net.cpp", "int net() { return 3; }\n"}}),
      0, {"[targets-not-loaded] toy::net"}, {"Findings"}, {}, {}};
  c["component_has_other_half"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + net + net_set}, {"toyConfig.cmake", on_request},
                {"toy.cpp", "int net();\nint toy() { return net(); }\n"}, {"net.cpp", "int net() { return 3; }\n"}}),
      0, {"Notes", "[undefined-symbols] target toy::toy", "gives toy::net only on request"}, {"Findings"}, {}, {}};
  // Two components give one macro two values.
  Files modes = toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(a INTERFACE)\nadd_library(b INTERFACE)\ntarget_compile_definitions(a INTERFACE MODE=1)\ntarget_compile_definitions(b INTERFACE MODE=2)\n"
                                                 "add_library(user_a OBJECT toy.cpp)\nadd_library(user_b OBJECT toy.cpp)\ntarget_link_libraries(user_a a)\ntarget_link_libraries(user_b b)\n"
                                                 "target_include_directories(user_a PRIVATE include)\ntarget_include_directories(user_b PRIVATE include)\ninstall(TARGETS a b EXPORT netTargets)\n"
                                                 "install(EXPORT netTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstall + kInstallConfig},
                          {"toyConfig.cmake", on_request}});
  for (std::string v : {"1", "2"}) modes["include/toy/mode" + v + ".h"] = "#pragma once\n#if MODE != " + v + "\n#error \"MODE\"\n#endif\n";
  c["components_with_one_macro"] = {modes, 0, {"[targets-not-loaded] toy::a, toy::b"}, {"Findings", "Notes"}, {}, {}};

  // All targets are in one file, and the config file looks for what toy::net
  // needs only if somebody asks for net.
  const std::string net_needs = kHead + "find_package(Threads REQUIRED)\n" + kStatic + net + net_uses + "target_link_libraries(net PUBLIC Threads::Threads)\ninstall(TARGETS net EXPORT toyTargets)\n" + kInstall + kInstallConfig;
  auto looks_if = [&](const std::string& condition) { return "include(CMakeFindDependencyMacro)\nif(" + condition + ")\n  find_dependency(Threads)\nendif()\n" + kConfig; };
  Files needs = net_headers;
  needs.insert({{"CMakeLists.txt", net_needs}, {"toyConfig.cmake", looks_if("\"net\" IN_LIST toy_FIND_COMPONENTS")}});
  c["dependency_of_a_component"] = {toy_with(needs), 0, {"[needs-components] target toy::net", "needs Threads::Threads", "Nothing found in 1 target. 1 thing not checked."}, {"Findings", "Notes"}, {}, {}};
  c["dependency_of_a_component_named"] = {toy_with(needs), 0, {"Nothing found in 2 targets."}, {"Not checked"}, {"--components", "net"}, {}};
  // The library's own module is found only under the same condition.
  Files module = needs;
  module["CMakeLists.txt"] = replace_all(replace_all(net_needs, "find_package(Threads", "list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)\nfind_package(Odd"), "Threads::Threads", "Other::odd") +
                             "install(FILES cmake/FindOdd.cmake DESTINATION lib/cmake/toy/modules)\n";
  module["cmake/FindOdd.cmake"] = "if(NOT TARGET Other::odd)\n  add_library(Other::odd INTERFACE IMPORTED)\nendif()\nset(Odd_FOUND 1)\n";
  module["toyConfig.cmake"] = "include(CMakeFindDependencyMacro)\nif(\"net\" IN_LIST toy_FIND_COMPONENTS)\n  list(APPEND CMAKE_MODULE_PATH \"${CMAKE_CURRENT_LIST_DIR}/modules\")\n  find_dependency(Odd)\nendif()\n" + kConfig;
  c["module_of_a_component"] = {toy_with(module), 0, {"[needs-components] target toy::net", "needs Other::odd"}, {"Findings"}, {}, {}};
  needs["toyConfig.cmake"] = looks_if("TOY_WITH_NET");
  c["dependency_under_a_condition"] = {toy_with(needs), 1, {"[forgotten-dependency] target toy::net", "only under a condition", "1 finding."}, {"needs-components"}, {}, {}};
  // The header needs a macro and a folder of the target that does not build.
  needs["toyConfig.cmake"] = "if(toy_FIND_COMPONENTS)\nendif()\n" + kConfig;
  c["headers_of_a_broken_target"] = {toy_with(needs), 1, {"[forgotten-dependency] target toy::net", "never finds it", "1 finding."}, {"needs-components"}, {}, {}};

  // The module that a pkg-config call asks for is not on this machine.
  c["pkg_config_module_not_here"] = {
      toy_with({{"toyConfig.cmake", "message(FATAL_ERROR \"The following required packages were not found:\\n\\n - nosuch>=2\\n\")\n"}}),
      2, {"[dependency-not-here] find_package(toy)", "asks for package nosuch, and"}, {"Findings"}, {}, {}};
  c["pkg_config_module_not_here_3_20"] = c["pkg_config_module_not_here"];
  c["pkg_config_module_not_here_3_20"].files["toyConfig.cmake"] = "message(STATUS \"Checking for module 'nosuch>=2'\")\nmessage(FATAL_ERROR \"A required package was not found\")\n";
  c["pkg_config_target_forgotten"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(PkgConfig::EXT INTERFACE IMPORTED)\n" + kStatic + "target_link_libraries(toy PUBLIC PkgConfig::EXT)\n" + kInstall + kInstallConfig}}),
      1, {"[forgotten-dependency] target toy::toy", "pkg_check_modules(EXT REQUIRED IMPORTED_TARGET ...)"}, {}, {}, {}};

  Files two_sets = toy_with({{"CMakeLists.txt", kHead + kStatic + net + net_set}, {"net.cpp", "int net() { return 3; }\n"},
                             {"toyConfig.cmake", "include(\"${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake\")\n" + kConfig}});
  c["export_sets_in_wrong_order"] = {two_sets, 1, {"[forgotten-dependency] find_package(toy)", "need toy::toy. <prefix>/lib/cmake/toy/toyTargets.cmake defines it"}, {"find_dependency"}, {}, {}};
  two_sets["toyConfig.cmake"] = kConfig + "include(\"${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake\")\n";
  c["healthy_two_export_sets"] = {two_sets, 0, {"Nothing found in 2 targets."}, {"Not checked", "Notes"}, {}, {}};
  two_sets["CMakeLists.txt"] = replace_all(two_sets["CMakeLists.txt"], "netTargets NAMESPACE toy:: DESTINATION lib/cmake/toy", "netTargets NAMESPACE net:: DESTINATION lib/cmake/net") +
                               "install(FILES netConfig.cmake DESTINATION lib/cmake/net)\n";
  two_sets["toyConfig.cmake"] = kConfig;
  two_sets["netConfig.cmake"] = "include(\"${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake\")\n";
  c["prefix_one_of_two_packages"] = {two_sets, 0, {}, {}, {}, {}};
  c["prefix_one_of_two_packages"].files["include/net/list.h"] = "#pragma once\nstd::vector<int> list();\n";
  c["prefix_one_of_two_packages"].files["netConfig.cmake"] = "include(CMakeFindDependencyMacro)\nfind_dependency(toy)\n" + two_sets["netConfig.cmake"];
  c["other_package_forgotten"] = {two_sets, 1, {"[forgotten-dependency] target net::net", "Package Dep defines it, so a find_dependency(Dep) call"}, {}, {}, {}};
  c["other_package_forgotten"].files = toy_with({{"CMakeLists.txt", kHead + "find_package(Dep REQUIRED PATHS ${CMAKE_SOURCE_DIR}/deps)\n" + kStatic + "add_library(net STATIC net.cpp)\ntarget_link_libraries(net PUBLIC Dep::dep)\ninstall(TARGETS net EXPORT netTargets)\n"
                                                             "install(EXPORT netTargets NAMESPACE net:: DESTINATION lib/cmake/net)\ninstall(FILES netConfig.cmake DESTINATION lib/cmake/net)\ninstall(FILES deps/DepConfig.cmake DESTINATION lib/cmake/Dep)\n" + kInstall + kInstallConfig},
                                                 {"deps/DepConfig.cmake", "add_library(Dep::dep INTERFACE IMPORTED)\n"}, {"net.cpp", "int net() { return 3; }\n"},
                                                 {"netConfig.cmake", two_sets["netConfig.cmake"]}});
  c["version_file_refuses"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "install(FILES toyConfigVersion.cmake DESTINATION lib/cmake/toy)\n"},
                                         {"toyConfigVersion.cmake", "set(PACKAGE_VERSION 1.0)\nset(PACKAGE_VERSION_UNSUITABLE TRUE)\n"}}),
                               1, {"[package-broken] find_package(toy)", "its version file refuses"}, {"fails while loading"}, {}, {}};
  c["other_package_not_looked_for"] = {two_sets, 1, {"[forgotten-dependency] find_package(net)", "a find_dependency(toy) call is probably missing"}, {}, {}, {}};

  two_sets["netConfig.cmake"] = "include(\"${CMAKE_CURRENT_LIST_DIR}/../toyy/toyConfig.cmake\")\ninclude(\"${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake\")\n";
  c["other_package_misspelled"] = {two_sets, 1, {"[package-broken] find_package(net)", "../toyy/toyConfig.cmake"}, {"forgotten-dependency"}, {}, {}};
  // A shared library with a version in its file name, and a target for a component.
  c["private_dependency_with_component"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\n" + outside + replace_all(kStatic, "toy STATIC", "toy SHARED") +
                                       "set_target_properties(toy PROPERTIES VERSION 1.2.3 SOVERSION 1)\ntarget_include_directories(toy PRIVATE ${EXT}/include)\n" + net + net_set},
                {"toyConfig.cmake", on_request}, {"net.cpp", "int net() { return 3; }\n"}, {"include/toy/toy.h", asks}}),
      1, {"[missing-header] #include <toy/toy.h>", "ext/include, but", "[targets-not-loaded] toy::net"}, {"external-header"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};

  // The mistake is in a dependency.
  c["dependency_forgets_its_own"] = {
      toy_with({{"CMakeLists.txt", kHead + "find_package(sloppy REQUIRED)\nadd_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n"
                                           "target_link_libraries(toy INTERFACE sloppy::sloppy)\ninstall(TARGETS toy EXPORT toyTargets)\n" + kInstall + kInstallConfig},
                {"deps/lib/cmake/sloppy/sloppyConfig.cmake", "add_library(sloppy::sloppy INTERFACE IMPORTED)\nset_target_properties(sloppy::sloppy PROPERTIES INTERFACE_LINK_LIBRARIES other::other)\n"},
                {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(sloppy)\n" + kConfig}}),
      1, {"[forgotten-dependency] target toy::toy", "links to other::other by way of "}, {}, {"--", "-DCMAKE_PREFIX_PATH=@SOURCE@/deps"}, {}};

  // Each target has a folder of its own, and one does not link to the other.
  Files folders = toy_with({{"include/toy/toy.h", ""}, {"include/toy/part.h", ""}, {"a/toy/a.h", "#pragma once\n"}, {"b/toy2/b.h", "#pragma once\n#include <toy/a.h>\n"},
                            {"CMakeLists.txt", kHead + "add_library(a INTERFACE)\nadd_library(b INTERFACE)\ntarget_include_directories(a INTERFACE $<INSTALL_INTERFACE:a>)\n"
                                               "target_include_directories(b INTERFACE $<INSTALL_INTERFACE:b>)\ninstall(TARGETS a b EXPORT toyTargets)\ninstall(DIRECTORY a b DESTINATION .)\n"
                                               "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n" + kInstallConfig}});
  c["header_of_another_target"] = {folders, 0, {"Notes", "[missing-header] #include <toy2/b.h>", "Only another target gives consumers that folder"}, {"Findings"}, {}, {}};
  folders["CMakeLists.txt"] += "target_link_libraries(b INTERFACE a)\n";
  c["healthy_folder_for_each_target"] = {folders, 0, {"Nothing found in 2 targets."}, {"Notes"}, {}, {}};

  // The config file makes its target in a function, from a name and a file.
  auto by_function = [](const std::string& properties) {
    return "function(toy_make name)\n  if(TARGET toy::${name})\n    return()\n  endif()\n  get_filename_component(root \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\n  add_library(toy::${name} STATIC IMPORTED)\n"
           "  set_target_properties(toy::${name} PROPERTIES IMPORTED_LOCATION \"${root}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${name}${CMAKE_STATIC_LIBRARY_SUFFIX}\"" + properties + ")\nendfunction()\ntoy_make(toy)\n";
  };
  const std::string no_export = replace_all(kStatic, " EXPORT toyTargets", "") + "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig;
  Files made = toy_with({{"CMakeLists.txt", kHead + no_export}, {"toyConfig.cmake", by_function(" INTERFACE_INCLUDE_DIRECTORIES \"${root}/include\"")}});
  c["healthy_target_by_function"] = {made, 0, {"Nothing found in 1 target."}, {"Not checked", "Notes"}, {"--headers"}, {}};
  c["library_of_unknown_type"] = {made, 1, {"[undefined-symbols] target toy::toy", "is a static library", "1 finding."}, {}, {}, {}};
  c["library_of_unknown_type"].files["toyConfig.cmake"] = replace_all(made["toyConfig.cmake"], "STATIC IMPORTED", "UNKNOWN IMPORTED");
  c["library_of_unknown_type"].files["toy.cpp"] = "int gone();\nint toy() { return gone(); }\n";

  // A target that only names library files, by path or as flags for the linker.
  const std::string root = "get_filename_component(root \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\n";
  auto names_files = [](const std::string& target, const std::string& links) {
    return "if(NOT TARGET toy::" + target + ")\n  add_library(toy::" + target + " INTERFACE IMPORTED)\nendif()\nset_target_properties(toy::" + target +
           " PROPERTIES INTERFACE_INCLUDE_DIRECTORIES \"${root}/include\" INTERFACE_LINK_LIBRARIES \"" + links + "\")\n";
  };
  const std::string libtoy = "${root}/lib/libtoy.a", libassist = "${root}/lib/libassist.a";
  Files named = toy_with({{"CMakeLists.txt", kHead + no_export + "add_library(assist STATIC assist.cpp)\ntarget_link_libraries(toy PRIVATE assist)\n"},
                          {"toy.cpp", "int assist();\nint toy() { return assist(); }\n"}, {"assist.cpp", "int assist() { return 1; }\n"},
                          {"toyConfig.cmake", root + names_files("toy", libtoy)}});
  c["named_library_lacks"] = {named, 1, {"[undefined-symbols] target toy::toy", "names <prefix>/lib/libtoy.a, a static library that uses 1 symbol", "assist()", "1 finding."}, {}, {}, {}};
  named["toyConfig.cmake"] = root + names_files("toy", "$<$<CONFIG:Debug>:${root}/lib/libtoyd.a>;$<$<CONFIG:Release>:" + libtoy + ">");
  c["named_library_by_configuration"] = {named, 1, {"names <prefix>/lib/libtoy.a, a static library", "1 finding."}, {}, {}, {}};
  named["toyConfig.cmake"] = root + names_files("toy", "-L${root}/lib;-ltoy");
  c["named_library_by_flag"] = {named, 1, {"names <prefix>/lib/libtoy.a, a static library", "1 finding."}, {}, {}, {}};
  named["CMakeLists.txt"] += "install(TARGETS assist)\n";
  named["toyConfig.cmake"] = root + names_files("toy", libtoy + ";" + libassist);
  c["healthy_named_libraries"] = {named, 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  named["toyConfig.cmake"] = root + names_files("toy", libassist + ";" + libtoy);
  c["named_libraries_in_wrong_order"] = {named, 1, {"[undefined-symbols] target toy::toy", "names <prefix>/lib/libtoy.a after a library that it needs", "1 finding."}, {}, {}, {}};
  named["toyConfig.cmake"] = root + names_files("core", libtoy) + names_files("toy", libtoy + ";" + libassist);
  c["named_library_split"] = {named, 0, {"Notes", "[undefined-symbols] target toy::core", "works together with toy::toy"}, {"Findings"}, {}, {}};
  named["CMakeLists.txt"] = kHead + replace_all(no_export, "toy STATIC", "toy SHARED");
  named["toyConfig.cmake"] = root + names_files("toy", "${root}/lib/libtoy.so");
  c["named_shared_library_lacks"] = {named, 1, {"names <prefix>/lib/libtoy.so, a shared library that uses 1 symbol", "1 finding."}, {}, {}, {}};

  // CMake always links the object files of such a library.
  c["object_library_lacks"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(replace_all(kStatic, "toy STATIC", "toy OBJECT"), "EXPORT toyTargets", "EXPORT toyTargets OBJECTS DESTINATION lib/toy") + kInstall + kInstallConfig},
                {"toy.cpp", "int gone();\nint toy() { return gone(); }\n"}}),
      1, {"[undefined-symbols] target toy::toy", "does not link even to an empty program", "gone("}, {"target-broken"}, {}, {}};

  // Toolchain files that decide where CMake looks, or that want to know something.
  auto with_chain = [](const std::string& chain) { return toy_with({{"cmake/chain.cmake", chain}}); };
  const std::vector<std::string> use_chain{"--", "-DCMAKE_TOOLCHAIN_FILE=cmake/chain.cmake"};
  c["toolchain_with_own_root"] = {with_chain("set(CMAKE_FIND_ROOT_PATH \"${CMAKE_CURRENT_LIST_DIR}/sysroot\")\nset(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)\n"),
                                  0, {"Nothing found in 1 target."}, {"Not checked"}, use_chain, {}};
  c["toolchain_replaces_prefix_path"] = {with_chain("set(CMAKE_PREFIX_PATH \"${CMAKE_CURRENT_LIST_DIR}/sysroot\")\n"), 0, {"Nothing found in 1 target."}, {"Not checked"}, use_chain, {}};
  c["toolchain_asks_for_variable"] = {with_chain("include(\"${CMAKE_CURRENT_LIST_DIR}/more.cmake\")\n"), 0, {"Nothing found in 1 target."}, {"Not checked"}, use_chain, {}};
  c["toolchain_asks_for_variable"].files["cmake/more.cmake"] = "set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES TOY_BOARD)\nif(NOT TOY_BOARD)\n  message(FATAL_ERROR \"set TOY_BOARD\")\nendif()\n";
  c["toolchain_asks_for_variable"].args.push_back("-DTOY_BOARD=one");
  c["system_name_for_consumers"] = {
      toy_with({{"toyConfig.cmake", "if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL \"toy64\")\n  message(FATAL_ERROR \"built for toy64\")\nendif()\n" + kConfig}}),
      0, {"Nothing found in 1 target."}, {}, {"--", "-DCMAKE_SYSTEM_NAME=Linux", "-DCMAKE_SYSTEM_PROCESSOR=toy64"}, {}};

  // Libraries that install a program too.
  const std::string tool = "add_executable(tool tool.cpp)\ntarget_link_libraries(tool PRIVATE toy)\n";
  Files with_tool = toy_with({{"CMakeLists.txt", kHead + kStatic + tool + "install(TARGETS tool EXPORT toyTargets)\n" + kInstall + kInstallConfig},
                              {"tool.cpp", "int toy();\nint main() { return toy(); }\n"}});
  c["healthy_program"] = {with_tool, 0, {"Nothing found in 1 target."}, {"Not checked", "Notes"}, {}, {}};
  with_tool["CMakeLists.txt"] = kHead + kStatic + tool + "install(TARGETS tool)\n" + kInstall +
                                "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\ninstall(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n";
  with_tool.erase("toyConfig.cmake");
  auto program_at = [&](const std::string& place) {
    Files f = with_tool;
    f["toyConfig.cmake.in"] = kConfig + root + "if(TARGET toy::tool)\n  return()\nendif()\nadd_executable(toy::tool IMPORTED)\nset_target_properties(toy::tool PROPERTIES IMPORTED_LOCATION \"" + place + "${CMAKE_EXECUTABLE_SUFFIX}\")\n";
    return f;
  };
  c["healthy_program_by_hand"] = {program_at("${root}/bin/tool"), 0, {"Nothing found in 1 target."}, {"Not checked", "Notes"}, {}, {}};
  c["program_not_there"] = {program_at("${root}/sbin/tool"), 1, {"[target-broken] target toy::tool", "<prefix>/sbin/tool", "1 finding."}, {}, {}, {}};
  c["program_in_old_prefix"] = {program_at("@CMAKE_INSTALL_PREFIX@/bin/tool"), 1, {"[fixed-prefix] target toy::tool", "<old prefix>/bin/tool", "1 finding."}, {}, {}, {}};
  const std::string tool_set = "install(TARGETS tool EXPORT toolTargets)\ninstall(EXPORT toolTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n";
  c["program_never_included"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + tool + tool_set + kInstall + kInstallConfig}, {"tool.cpp", with_tool["tool.cpp"]}}),
                                 0, {"[targets-not-included] toy::tool"}, {"Findings"}, {}, {}};
  c["package_with_programs_only"] = {toy_with({{"CMakeLists.txt", kHead + "add_executable(toy toy.cpp)\ninstall(TARGETS toy EXPORT toyTargets)\n" + kInstall + kInstallConfig}, {"toy.cpp", "int main() { return 0; }\n"}}),
                                     2, {"[no-targets] package toy"}, {"Findings"}, {}, {}};

  // Nothing links to a program or a plugin, so only the system's loader would miss
  // a library that they need.
  const std::string helper = "add_library(helper SHARED helper.cpp)\n";
  auto needs_helper = [&](const std::string& code) {
    return toy_with({{"CMakeLists.txt", kHead + kStatic + helper + code + kInstall + kInstallConfig}, {"helper.cpp", "int helper() { return 0; }\n"},
                     {"tool.cpp", "int helper();\nint main() { return helper(); }\n"}, {"plug.cpp", "int helper();\nextern \"C\" int plug() { return helper(); }\n"}});
  };
  const std::string tool_with_helper = "add_executable(tool tool.cpp)\ntarget_link_libraries(tool PRIVATE helper)\ninstall(TARGETS tool EXPORT toyTargets)\n",
                    plugin = "add_library(plug MODULE plug.cpp)\ntarget_link_libraries(plug PRIVATE helper)\ninstall(TARGETS plug DESTINATION lib/toy/plugins)\n",
                    in_folder = "install(TARGETS helper DESTINATION lib/toy)\n";
  auto rpath = [](const std::string& target, const std::string& value) { return "set_target_properties(" + target + " PROPERTIES INSTALL_RPATH \"" + value + "\")\n"; };
  c["program_lacks_library"] = {needs_helper(tool_with_helper), 1, {"[library-not-found] <prefix>/bin/tool", "needs libhelper.so", "was not installed", "1 finding."}, {}, {}, {}};
  c["program_library_in_folder"] = {needs_helper(tool_with_helper + in_folder), 1, {"[library-not-found] <prefix>/bin/tool", "installed as <prefix>/lib/toy/libhelper.so"}, {}, {}, {}};
  const Files old_tool = needs_helper(tool_with_helper + in_folder + rpath("tool", "${CMAKE_INSTALL_PREFIX}/lib/toy"));
  c["program_library_in_old_prefix"] = {old_tool, 1, {"[fixed-prefix] <prefix>/bin/tool", "libhelper.so", "1 finding."}, {}, {}, {}};
  c["program_library_in_old_prefix_allowed"] = {old_tool, 0, {"[fixed-prefix] <prefix>/bin/tool"}, {"Findings"}, {"--allow-fixed-prefix"}, {}};
  c["plugin_lacks_library"] = {needs_helper(plugin), 1, {"[library-not-found] <prefix>/lib/toy/plugins/libplug.so", "was not installed", "1 finding."}, {}, {}, {}};
  c["plugin_library_beside_it"] = {needs_helper(plugin + "install(TARGETS helper DESTINATION lib/toy/plugins)\n"), 1, {"[library-not-found] <prefix>/lib/toy/plugins/libplug.so"}, {}, {}, {}};
  c["healthy_program_with_library"] = {needs_helper(tool_with_helper + plugin + in_folder + rpath("tool", "$ORIGIN/../lib/toy") + rpath("plug", "$ORIGIN/..")), 0,
                                       {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  // The system or LD_LIBRARY_PATH knows this folder.
  c["healthy_library_in_lib"] = {needs_helper(tool_with_helper + plugin + "install(TARGETS helper)\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  Files by_script = needs_helper(replace_all(tool_with_helper, "tool EXPORT toyTargets", "tool DESTINATION libexec") + in_folder + "install(PROGRAMS tool DESTINATION bin)\n");
  by_script["tool"] = "#!/bin/sh\nhere=$(dirname \"$0\")/..\nLD_LIBRARY_PATH=$here/lib/toy exec \"$here/libexec/tool\"\n";
  c["healthy_program_by_script"] = {by_script, 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  // The program that loads the plugin has loaded the library before it.
  c["healthy_plugin_of_a_program"] = {needs_helper(tool_with_helper + plugin + in_folder + rpath("tool", "$ORIGIN/../lib/toy")), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};

  // A program that takes plugins: they link to it and include its headers. Visual
  // Studio's linker makes no .lib file for a program that exports nothing.
  const std::string exported = "#ifdef _WIN32\n__declspec(dllexport) int toy_exported() { return 2; }\n#endif\n";
  auto host = [&](const std::string& code) {
    return toy_with({{"CMakeLists.txt", kHead + "add_executable(toy toy.cpp)\nset_target_properties(toy PROPERTIES ENABLE_EXPORTS ON)\n" +
                                            replace_all(replace_all(kStatic, "add_library(toy STATIC toy.cpp)\n", ""), "install(TARGETS toy EXPORT toyTargets)",
                                                        "install(TARGETS toy EXPORT toyTargets RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)") + code + kInstall + kInstallConfig},
                     {"toy.cpp", "#include <toy/toy.h>\n" + exported + "int toy() { return 1; }\nint main() { return 0; }\n"}});
  };
  c["healthy_program_with_plugins"] = {host(""), 0, {"built a consumer for toy::toy", "Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["program_with_plugins_forgets"] = {host("find_package(Threads REQUIRED)\ntarget_link_libraries(toy PUBLIC Threads::Threads)\n"), 1,
                                       {"[forgotten-dependency] target toy::toy", "Threads::Threads"}, {}, {}, {}};
  Files program_header = host("");
  program_header["CMakeLists.txt"] = replace_all(program_header["CMakeLists.txt"], "install(DIRECTORY include/ DESTINATION include)", "install(FILES include/toy/toy.h DESTINATION include/toy)");
  c["program_with_plugins_header_missing"] = {program_header, 1, {"[missing-header]", "part.h"}, {}, {}, {}};
  // Only for the names in a backtrace, so nobody links to it.
  c["program_with_exports_only"] = {toy_with({{"CMakeLists.txt", kHead + "add_executable(toy toy.cpp)\nset_target_properties(toy PROPERTIES ENABLE_EXPORTS ON)\n"
                                                "install(TARGETS toy EXPORT toyTargets RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)\n" + replace_all(kInstall, "install(DIRECTORY include/ DESTINATION include)\n", "") + kInstallConfig},
                                              {"toy.cpp", "#include \"include/toy/toy.h\"\n" + exported + "int toy() { return 0; }\nint main() { return toy(); }\n"}}),
                                    2, {"[no-targets] package toy"}, {"Findings"}, {}, {}};
  c["plugin_not_there"] = {toy_with({{"toyConfig.cmake", kConfig + "add_library(toy::plug MODULE IMPORTED)\nset_target_properties(toy::plug PROPERTIES IMPORTED_LOCATION \"${CMAKE_CURRENT_LIST_DIR}/plug.so\")\n"}}), 1,
                           {"[target-broken] target toy::plug", "is a plugin, and its file is not there", "1 finding."}, {}, {}, {}};

  // Programs, plugins and libraries in the forms that macOS and Windows have.
  // toy.dll with every symbol, so that Visual Studio's linker makes a .lib file.
  const std::string dll = shared + "set_target_properties(toy PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)\n";
  const std::string plug_code = "extern \"C\"\n#ifdef _WIN32\n__declspec(dllexport)\n#endif\nint plug() { return 1; }\n";
  auto with_code = [&](const std::string& library, const std::string& code) {
    return toy_with({{"CMakeLists.txt", kHead + library + code + kInstall + kInstallConfig}, {"plug.cpp", plug_code}, {"tool.cpp", "int toy();\nint main() { return toy(); }\n"}});
  };
  c["healthy_shared"] = {with_code(dll, ""), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_shared_debug"] = {with_code(dll + "set_target_properties(toy PROPERTIES DEBUG_POSTFIX d)\n", ""), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {"--", "-DCMAKE_BUILD_TYPE=Debug"}, {}};
  // Such a file has the paths of the author's folders in it, and that is normal.
  c["healthy_debug_information"] = {with_code(dll, "if(MSVC)\n  install(FILES $<TARGET_PDB_FILE:toy> DESTINATION bin)\nendif()\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {"--", "-DCMAKE_BUILD_TYPE=Debug"}, {}};
  // A plugin for the programs of others, and a program that is beside the library.
  c["healthy_plugin_exported"] = {with_code(dll, "add_library(plug MODULE plug.cpp)\ninstall(TARGETS plug EXPORT toyTargets RUNTIME DESTINATION lib/toy LIBRARY DESTINATION lib/toy)\n"),
                                  0, {"built a consumer for toy::toy"}, {"Findings"}, {}, {}};
  c["healthy_shared_and_program"] = {with_code(dll, "if(APPLE)\n  set(CMAKE_INSTALL_RPATH @loader_path/../lib)\nelse()\n  set(CMAKE_INSTALL_RPATH $ORIGIN/../lib)\nendif()\n" + tool + "install(TARGETS tool EXPORT toyTargets)\n"),
                                     0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_plugin_by_hand"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + "add_library(plug MODULE plug.cpp)\nset_target_properties(plug PROPERTIES PREFIX \"\")\ninstall(TARGETS plug DESTINATION lib/toy)\n" + kInstall + kInstallConfig},
                                           {"plug.cpp", plug_code},
                                           {"toyConfig.cmake", kConfig + "if(NOT TARGET toy::plug)\n  add_library(toy::plug MODULE IMPORTED)\n  set_target_properties(toy::plug PROPERTIES IMPORTED_LOCATION "
                                                               "\"${CMAKE_CURRENT_LIST_DIR}/../../toy/plug${CMAKE_SHARED_MODULE_SUFFIX}\")\nendif()\n"}}),
                                 0, {"Nothing found in 1 target."}, {"Findings", "Notes"}, {}, {}};

  // Windows: the target of a DLL has two files.
  auto dll_by_hand = [&](const std::string& properties) {
    return toy_with({{"CMakeLists.txt", kHead + replace_all(dll, "install(TARGETS toy EXPORT toyTargets)", "install(TARGETS toy)") + "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig},
                     {"toyConfig.cmake", "if(TARGET toy::toy)\n  return()\nendif()\n" + root + "add_library(toy::toy SHARED IMPORTED)\nset_target_properties(toy::toy PROPERTIES INTERFACE_INCLUDE_DIRECTORIES \"${root}/include\" " + properties + ")\n"}});
  };
  const std::string dll_file = "IMPORTED_LOCATION \"${root}/bin/${CMAKE_SHARED_LIBRARY_PREFIX}toy.dll\"";
  c["healthy_dll_by_hand"] = {dll_by_hand(dll_file + " IMPORTED_IMPLIB \"${root}/lib/${CMAKE_IMPORT_LIBRARY_PREFIX}toy${CMAKE_IMPORT_LIBRARY_SUFFIX}\""), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["dll_without_import_library"] = {dll_by_hand(dll_file), 1, {"target toy::toy", "NO consumer builds for toy::toy", "1 finding."}, {}, {}, {}};
  c["dll_import_library_misspelled"] = {dll_by_hand(dll_file + " IMPORTED_IMPLIB \"${root}/lib/toyy.lib\""), 1, {"[library-not-found] target toy::toy", "toyy.lib", "1 finding."}, {}, {}, {}};
  c["dll_not_installed"] = {with_code(replace_all(dll, "install(TARGETS toy EXPORT toyTargets)", "install(TARGETS toy EXPORT toyTargets)\ninstall(CODE \"file(GLOB dll \\\"\\${CMAKE_INSTALL_PREFIX}/bin/*.dll\\\")\\nfile(REMOVE \\${dll})\")"), ""), 1,
                            {"[package-broken] find_package(toy)", "toy.dll", "1 finding."}, {}, {}, {}};
  c["healthy_window_program"] = {with_code(dll, "add_executable(tool WIN32 window.cpp)\ntarget_link_libraries(tool PRIVATE toy)\ninstall(TARGETS tool EXPORT toyTargets)\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_window_program"].files["window.cpp"] = "#include <windows.h>\nint toy();\nint WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return toy(); }\n";

  // macOS: frameworks, bundles and applications.
  auto framework = [&](const std::string& headers, const std::string& more) {
    return with_code("add_library(toy SHARED toy.cpp " + replace_all(headers, ";", " ") + ")\ntarget_include_directories(toy PRIVATE include)\nset_target_properties(toy PROPERTIES FRAMEWORK ON PUBLIC_HEADER \"" + headers + "\")\n"
                     "install(TARGETS toy EXPORT toyTargets FRAMEWORK DESTINATION Library/Frameworks)\n" + more, "");
  };
  auto only_framework = [&](Files f) {
    f["CMakeLists.txt"] = replace_all(f["CMakeLists.txt"], "install(DIRECTORY include/ DESTINATION include)\n", "");
    return f;
  };
  const std::string both_headers = "include/toy/toy.h;include/toy/part.h";
  c["healthy_framework"] = {only_framework(framework(both_headers, "")), 0, {"Nothing found in 1 target.", "[headers] <prefix>/Library/Frameworks/toy.framework"}, {"Findings", "Notes"}, {}, {}};
  c["healthy_framework_and_headers"] = {framework(both_headers, ""), 0, {"Nothing found in 1 target."}, {"Findings", "Notes"}, {}, {}};
  c["healthy_framework_headers_only_outside"] = {framework("", "target_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n"), 0, {"Nothing found in 1 target."}, {"Findings", "Notes", "Not checked"}, {}, {}};
  // PUBLIC_HEADER does nothing for a file that is not a source of the target.
  Files no_sources = only_framework(framework(both_headers, ""));
  no_sources["CMakeLists.txt"] = replace_all(no_sources["CMakeLists.txt"], "SHARED toy.cpp include/toy/toy.h include/toy/part.h", "SHARED toy.cpp");
  c["framework_without_headers"] = {no_sources, 1, {"[no-headers]", "1 finding."}, {}, {}, {}};
  c["healthy_plugin_bundle"] = {with_code(dll, "add_library(plug MODULE plug.cpp)\nset_target_properties(plug PROPERTIES BUNDLE ON)\ninstall(TARGETS plug EXPORT toyTargets LIBRARY DESTINATION lib/toy)\n"),
                                0, {"built a consumer for toy::toy"}, {"Findings"}, {}, {}};
  c["healthy_application"] = {with_code(kStatic, "add_executable(tool MACOSX_BUNDLE tool.cpp)\ntarget_link_libraries(tool PRIVATE toy)\ninstall(TARGETS tool EXPORT toyTargets BUNDLE DESTINATION .)\n"),
                              0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  Files application = host("set_target_properties(toy PROPERTIES MACOSX_BUNDLE ON)\n");
  application["CMakeLists.txt"] = replace_all(application["CMakeLists.txt"], "RUNTIME DESTINATION bin", "BUNDLE DESTINATION Applications");
  c["healthy_application_with_plugins"] = {application, 0, {"built a consumer for toy::toy", "Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  application["CMakeLists.txt"] = replace_all(application["CMakeLists.txt"], "install(DIRECTORY include/ DESTINATION include)", "install(FILES include/toy/toy.h DESTINATION include/toy)");
  c["application_with_plugins_header_missing"] = {application, 1, {"[missing-header]", "part.h", "1 finding."}, {}, {}, {}};
  // The linker takes the .tbd file that is beside the library.
  const std::string stub = "set_target_properties(toy PROPERTIES ENABLE_EXPORTS ON)\n";
  c["healthy_text_stub"] = {with_code(replace_all(dll, "install(", stub + "install("), ""), 0, {"Nothing found in 1 target."}, {"Findings", "Notes"}, {}, {}};
  // install() looks at the property, so this is too late and the .tbd file stays behind.
  c["text_stub_too_late"] = {with_code(dll + stub, ""), 1, {"[target-broken] target toy::toy", "IMPORTED_IMPLIB", "1 finding."}, {}, {}, {}};
  c["healthy_dylib_by_hand"] = {dll_by_hand("IMPORTED_LOCATION \"${root}/lib/libtoy.dylib\" IMPORTED_SONAME @rpath/libtoy.dylib"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["dylib_misspelled"] = {dll_by_hand("IMPORTED_LOCATION \"${root}/lib/libtoyy.dylib\""), 1, {"[library-not-found] target toy::toy", "libtoyy.dylib", "1 finding."}, {}, {}, {}};

  // Version files that are not from CMake's own function.
  const std::string version_by_hand = "set(PACKAGE_VERSION \"1.0\")\nif(PACKAGE_VERSION VERSION_LESS PACKAGE_FIND_VERSION)\n  set(PACKAGE_VERSION_COMPATIBLE FALSE)\n"
                              "else()\n  set(PACKAGE_VERSION_COMPATIBLE TRUE)\nendif()\n";
  auto version_file = [&](const std::string& name, const std::string& text) {
    return toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "install(FILES " + name + " DESTINATION lib/cmake/toy)\n"}, {name, text}});
  };
  c["healthy_version_file"] = {version_file("toyConfigVersion.cmake", version_by_hand), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_version_beta"] = {version_file("toyConfigVersion.cmake", replace_all(version_by_hand, "1.0", "1.0-beta")), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["version_file_only_the_number"] = {version_file("toyConfigVersion.cmake", "set(PACKAGE_VERSION 1.0)\n"), 1, {"[version-refused] find_package(toy 1.0)", "1 finding."}, {}, {}, {}};
  c["version_file_not_filled_in"] = {version_file("toyConfigVersion.cmake", replace_all(version_by_hand, "1.0", "@PROJECT_VERSION@")), 1,
                                     {"[version-refused] find_package(toy 1.0)", "@PROJECT_VERSION@", "1 finding."}, {}, {}, {}};
  c["version_file_not_looked_for"] = {version_file("toyVersion.cmake", version_by_hand), 1,
                                      {"[version-refused] find_package(toy 1.0)", "toyVersion.cmake", "toyConfigVersion.cmake or toyConfig-version.cmake"}, {}, {}, {}};
  c["version_file_in_wrong_order"] = {version_file("toyVersionConfig.cmake", version_by_hand), 1, {"[version-refused] find_package(toy 1.0)", "1 finding."}, {}, {}, {}};
  Files basic = toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + "include(CMakePackageConfigHelpers)\n"
                           "write_basic_package_version_file(${CMAKE_BINARY_DIR}/toyVersion.cmake COMPATIBILITY SameMajorVersion)\n"
                           "install(FILES ${CMAKE_BINARY_DIR}/toyVersion.cmake DESTINATION lib/cmake/toy)\n"}});
  c["version_file_with_wrong_name"] = {basic, 1, {"[version-refused] find_package(toy 1.0)"}, {}, {}, {}};
  basic["toyConfig.cmake"] = "include(\"${CMAKE_CURRENT_LIST_DIR}/toyVersion.cmake\")\n" + kConfig;
  c["healthy_version_for_the_config"] = {basic, 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};

  // A version file that find_package never sees, because it is somewhere else.
  const std::string basic_file = "include(CMakePackageConfigHelpers)\nwrite_basic_package_version_file(${CMAKE_BINARY_DIR}/toyConfigVersion.cmake COMPATIBILITY SameMajorVersion)\n",
                    install_version = "install(FILES ${CMAKE_BINARY_DIR}/toyConfigVersion.cmake DESTINATION ";
  auto version_at = [&](const std::string& code) { return toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + basic_file + code}}); };
  c["version_file_in_another_folder"] = {version_at(install_version + "share/toy)\n"), 1, {"[version-refused] find_package(toy 1.0)", "<prefix>/share/toy/toyConfigVersion.cmake", "1 finding."}, {}, {}, {}};
  c["version_file_not_installed"] = {version_at(""), 1, {"[version-refused] find_package(toy 1.0)", "has toyConfigVersion.cmake", "was not installed", "1 finding."}, {}, {}, {}};
  c["version_file_only_in_source"] = {toy_with({{"cmake/toyConfigVersion.cmake", version_by_hand}}), 1, {"[version-refused] find_package(toy 1.0)", "was not installed", "1 finding."}, {}, {}, {}};
  c["healthy_version_file_twice"] = {version_at(install_version + "share/toy)\n" + install_version + "lib/cmake/toy)\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};

  // What find_package changes for the whole project of the consumer.
  auto with_config = [&](const std::string& code) { return toy_with({{"toyConfig.cmake", code + kConfig}}); };
  c["config_changes_flags"] = {with_config("set(CMAKE_CXX_FLAGS \"${CMAKE_CXX_FLAGS} -DTOY_LOUD\")\n"), 0, {"[changes-consumer] find_package(toy)", "CMAKE_CXX_FLAGS"}, {"Findings", "Not checked"}, {}, {}};
  c["config_changes_standard"] = {with_config("set(CMAKE_CXX_STANDARD 17)\n"), 0, {"[changes-consumer] find_package(toy)", "CMAKE_CXX_STANDARD"}, {"Findings", "Not checked"}, {}, {}};
  Files setup = with_config("include(\"${CMAKE_CURRENT_LIST_DIR}/../../../share/toy/setup.cmake\")\n");
  setup["setup.cmake"] = "set(CMAKE_CXX_STANDARD 20)\nset(CMAKE_C_FLAGS -DTOY_LOUD)\n";
  setup["CMakeLists.txt"] += "install(FILES setup.cmake DESTINATION share/toy)\n";
  c["config_changes_in_another_folder"] = {setup, 0, {"[changes-consumer] find_package(toy)", "CMAKE_CXX_STANDARD", "CMAKE_C_FLAGS"}, {"Findings", "Not checked"}, {}, {}};
  c["config_drops_module_path"] = {with_config("set(CMAKE_MODULE_PATH \"${CMAKE_CURRENT_LIST_DIR}\")\n"), 0, {"[changes-consumer] find_package(toy)", "CMAKE_MODULE_PATH"}, {"Findings", "Not checked"}, {}, {}};
  c["config_adds_definitions"] = {with_config("add_definitions(-DTOY_LOUD)\nset(CMAKE_FIND_LIBRARY_SUFFIXES .toy)\n"), 0,
                                  {"[changes-consumer] find_package(toy)", "CMAKE_FIND_LIBRARY_SUFFIXES", "COMPILE_DEFINITIONS"}, {"Findings", "Not checked"}, {}, {}};
  c["healthy_config_polite"] = {with_config("list(APPEND CMAKE_MODULE_PATH \"${CMAKE_CURRENT_LIST_DIR}\")\nif(NOT CMAKE_CXX_STANDARD)\n  set(CMAKE_CXX_STANDARD 17)\nendif()\n"
                                            "set(toy_saved ${CMAKE_FIND_LIBRARY_SUFFIXES})\nset(CMAKE_FIND_LIBRARY_SUFFIXES .toy)\nset(CMAKE_FIND_LIBRARY_SUFFIXES ${toy_saved})\n"
                                            "macro(toy_setup)\n  add_definitions(-DTOY_LOUD)\nendmacro()\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  // The note about C must not come from the standard that the small project asks for.
  c["config_refuses_newer_standard"] = {with_config("if(CMAKE_CXX_STANDARD GREATER 17)\n  message(FATAL_ERROR \"toy: C++17 at most\")\nendif()\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};

  // Two parts of a project, or another library, ask for the package again.
  const std::string imported = "add_library(toy::again INTERFACE IMPORTED)\n";
  c["second_find_package"] = {with_config(imported), 0, {"[second-find-package] find_package(toy)", "toy::again"}, {"Findings", "Not checked"}, {}, {}};
  c["healthy_second_find_package"] = {with_config("if(NOT TARGET toy::again)\n  " + imported + "endif()\n"), 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {}, {}};

  // Functions are not called, but some mistakes in them can be read.
  auto with_function = [&](const std::string& code, const std::string& install = "install(FILES toy.in DESTINATION lib/cmake/toy)\n") {
    return toy_with({{"CMakeLists.txt", kHead + kStatic + kInstall + kInstallConfig + install}, {"toy.in", "x\n"}, {"toyConfig.cmake", code + kConfig}});
  };
  auto function = [](const std::string& body) { return "function(toy_add t)\n  " + body + "\nendfunction()\n"; };
  const std::string here = "set(toy_here \"${CMAKE_CURRENT_LIST_DIR}\")\n", fill_in = "configure_file(\"${toy_here}/toy.in\" ${t}.txt)";
  c["function_in_wrong_folder"] = {with_function(function("configure_file(\"${CMAKE_CURRENT_LIST_DIR}/toy.in\" ${t}.txt)")), 1,
                                   {"[function-broken] function toy_add", "CMAKE_CURRENT_LIST_DIR", "1 finding."}, {}, {}, {}};
  c["function_file_not_installed"] = {with_function(here + function(fill_in), ""), 1, {"[function-broken] function toy_add", "<prefix>/lib/cmake/toy/toy.in", "not installed", "1 finding."}, {}, {}, {}};
  c["function_names_missing_target"] = {with_function(function("target_link_libraries(${t} PRIVATE toy::core)")), 1, {"[function-broken] function toy_add", "toy::core", "1 finding."}, {}, {}, {}};
  c["healthy_functions"] = {with_function(here + function(fill_in + "\n  if(TARGET toy::core)\n    target_link_libraries(${t} PRIVATE toy::core)\n  endif()\n  target_link_libraries(${t} PRIVATE toy::toy)\n"
                                                                "  include(\"${toy_here}/part.h\" OPTIONAL)\n  file(WRITE \"${toy_here}/part.h\" text)\n  if(EXISTS \"${CMAKE_CURRENT_LIST_DIR}/toy.cfg\")\n    include(\"${CMAKE_CURRENT_LIST_DIR}/toy.cfg\")\n  endif()") +
                                          "function(toy_read)\n  file(READ \"${CMAKE_CURRENT_LIST_DIR}/toy.in\" text)\nendfunction()\ntoy_read()\n"), 0,
                            {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};

  c["healthy_function_conditions"] = {with_function(here + "function(toy_prepare)\n  file(WRITE \"${toy_here}/made.in\" text)\nendfunction()\n" +
                                                    function("toy_prepare()\n  configure_file(\"${toy_here}/made.in\" ${t}.txt)\n  if(TOY_HAS_CORE)\n    target_link_libraries(${t} PRIVATE toy::core)\n  endif()")), 0,
                                      {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_function_conditions"].files["made.in"] = "x\n";

  // Packages that enable a language or need one.
  c["language_without_compiler"] = {toy_with({{"toyConfig.cmake", "enable_language(ISPC)\n" + kConfig}}), 2,
                                    {"[dependency-not-here] find_package(toy)", "ISPC"}, {"Findings"}, {}, {}};
  const std::string tries_c = "include(CheckCSourceCompiles)\ncheck_c_source_compiles(\"int main(void) { return 0; }\" TOY_C_WORKS)\n" + kConfig;
  c["config_needs_c"] = {toy_with({{"toyConfig.cmake", tries_c}}), 0, {"[needs-language] find_package(toy)", "project(app LANGUAGES CXX)"}, {"Findings", "Not checked"}, {}, {}};
  c["config_asks_for_c_compiler"] = {toy_with({{"toyConfig.cmake", "if(NOT CMAKE_C_COMPILER)\n  message(FATAL_ERROR \"toy: enable C\")\nendif()\n" + kConfig}}), 0,
                                     {"[needs-language] find_package(toy)", "toy: enable C"}, {"Findings", "Not checked"}, {}, {}};
  c["healthy_config_enables_c"] = {toy_with({{"toyConfig.cmake", "enable_language(C)\n" + tries_c}}), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["source_for_consumers_in_c"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + "target_sources(toy INTERFACE $<INSTALL_INTERFACE:$<INSTALL_PREFIX>/src/hook.c>)\ninstall(FILES hook.c DESTINATION src)\n" +
                                                   kInstall + kInstallConfig}, {"hook.c", "int hook(void) { return 1; }\n"}}), 0,
                                    {"[needs-language] target toy::toy", "hook.c"}, {"Findings", "Not checked"}, {}, {}};

  // The same place, but only a function of the config file knows the name.
  c["target_by_function_in_old_prefix"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(no_export, kInstallConfig, "") + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\ninstall(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                {"toyConfig.cmake", ""}, {"toyConfig.cmake.in", replace_all(by_function(" INTERFACE_INCLUDE_DIRECTORIES \"${root}/include\""), "set_target_properties", "set(root \"@CMAKE_INSTALL_PREFIX@\")\n  set_target_properties")}}),
      1, {"[fixed-prefix] target toy::toy"}, {"no-targets", "undefined-symbols"}, {}, {}};

  // Headers of a C library that are no C++.
  Files only_c = toy_with({{"CMakeLists.txt", replace_all(kHead, "LANGUAGES CXX", "LANGUAGES C") + replace_all(kStatic, "toy.cpp", "toy.c") + kInstall + kInstallConfig},
                           {"toy.cpp", "\n"}, {"toy.c", "#include <toy/toy.h>\nint toy(struct toy_part* p) { return p->new; }\n"},
                           {"include/toy/toy.h", "#pragma once\n#include \"part.h\"\nint toy(struct toy_part* p);\n"}, {"include/toy/part.h", "#pragma once\nstruct toy_part { int new; };\n"}});
  c["healthy_c_header"] = {only_c, 0, {"Nothing found in 1 target."}, {"Notes"}, {"--headers"}, {}};
  only_c["include/toy/part.h"] = "#pragma once\nstruct toy_part { TOY_INT new; };\n";
  only_c["CMakeLists.txt"] += "target_compile_definitions(toy PRIVATE TOY_INT=int)\n";
  c["type_forgotten_in_c_header"] = {only_c, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_INT=int"}, {}, {}, {}};
  c["macro_forgotten_in_c_header"] = {only_c, 1, {"[needs-author-flags] #include <toy/toy.h>", "compiles with -DTOY_SIZE=4"}, {}, {}, {}};
  c["macro_forgotten_in_c_header"].files["include/toy/part.h"] = "#pragma once\nstruct toy_part { int size[TOY_SIZE]; int new; };\n";
  c["macro_forgotten_in_c_header"].files["CMakeLists.txt"] = replace_all(only_c["CMakeLists.txt"], "TOY_INT=int", "TOY_SIZE=4");
  // The macro comes with a target that is not the first one with this folder.
  only_c["CMakeLists.txt"] = replace_all(kHead, "LANGUAGES CXX", "LANGUAGES C CXX") + "add_library(a STATIC a.cpp)\ntarget_include_directories(a PUBLIC $<INSTALL_INTERFACE:include>)\ninstall(TARGETS a EXPORT toyTargets)\n" +
                             replace_all(kStatic, "toy.cpp", "toy.c") + "target_compile_definitions(toy PUBLIC TOY_INT=int)\n" + kInstall + kInstallConfig;
  only_c["a.cpp"] = "int a() { return 1; }\n";
  c["healthy_macro_in_c_header"] = {only_c, 0, {"Nothing found in 2 targets."}, {"needs-author-flags"}, {}, {}};

  // Consumers in C++ have no Fortran libraries by themselves.
  c["fortran_runtime"] = {
      toy_with({{"CMakeLists.txt", kHead + "enable_language(Fortran)\n" + replace_all(kStatic, "toy.cpp", "toy.cpp say.f90") + kInstall + kInstallConfig}, {"say.f90", "subroutine say()\n  print *, 1\nend subroutine\n"}}),
      0, {"Notes", "[undefined-symbols] target toy::toy", "needs the libraries of Fortran"}, {"Findings"}, {}, {}};

  made["toyConfig.cmake"] = by_function("");
  c["target_by_function_without_folder"] = {made, 1, {"[headers-unreachable]", "no target gives consumers an include folder"}, {"no-targets"}, {}, {}};
  made["toyConfig.cmake"] = "if(TOY_STATIC)\n  add_library(toy::toy STATIC IMPORTED)\nendif()\n";
  c["target_under_a_condition"] = {made, 2, {"[no-targets]", "[targets-not-loaded] toy::toy"}, {"never includes it", "Findings"}, {}, {}};
  c["target_of_targets_by_function"] = {
      toy_with({{"toyConfig.cmake", kConfig + "function(toy_all space)\n  add_library(${space}::all INTERFACE IMPORTED)\n"
                                              "  set_target_properties(${space}::all PROPERTIES INTERFACE_LINK_LIBRARIES \"toy::toy;toy::tooy\")\nendfunction()\ntoy_all(toy)\n"}}),
      1, {"target toy::all", "toy::tooy"}, {}, {}, {}};

  // Nobody can read from the file that toy::net gives this folder.
  c["header_of_a_target_by_function"] = {
      toy_with({{"CMakeLists.txt", kHead + replace_all(no_export, "DESTINATION include)", "DESTINATION include/toy-1.0)") + "add_library(net STATIC net.cpp)\ninstall(TARGETS net)\ninstall(FILES plug.h DESTINATION include/net-1.0)\n"},
                {"net.cpp", "int net() { return 3; }\n"}, {"plug.h", "#pragma once\n"},
                {"toyConfig.cmake", by_function(" INTERFACE_INCLUDE_DIRECTORIES \"${root}/include/${name}-1.0\"") + "foreach(part IN LISTS toy_FIND_COMPONENTS)\n  toy_make(${part})\nendforeach()\n"}}),
      0, {"Nothing found in 1 target."}, {"Notes"}, {}, {}};
  c["header_of_a_target_by_function_named"] = {c["header_of_a_target_by_function"].files, 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {"--components", "net"}, {}};

  // The name of the package that toy::net needs is in a list, and a function reads it.
  Files listed = net_headers;
  listed.insert({{"CMakeLists.txt", net_needs},
                 {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nset(toy_net_needs Threads)\nfunction(toy_look part)\n  foreach(name IN LISTS toy_${part}_needs)\n"
                                     "    find_dependency(${name})\n  endforeach()\nendfunction()\nforeach(part IN LISTS toy_FIND_COMPONENTS)\n  toy_look(${part})\nendforeach()\n" + kConfig}});
  c["dependency_in_a_list"] = {toy_with(listed), 0, {"[needs-components] target toy::net", "needs Threads::Threads"}, {"Findings"}, {}, {}};
  c["dependency_in_a_list_named"] = {toy_with(listed), 0, {"Nothing found in 2 targets."}, {"Not checked"}, {"--components", "net"}, {}};
  listed["toyConfig.cmake"] = replace_all(listed["toyConfig.cmake"], "needs Threads", "needs Other");
  c["dependency_not_in_the_list"] = {toy_with(listed), 1, {"[forgotten-dependency] target toy::net", "1 finding."}, {"needs-components"}, {}, {}};
  // The components of the other package are in a variable too.
  listed["CMakeLists.txt"] = replace_all(net_needs, "find_package(Threads REQUIRED)", "find_package(Big REQUIRED COMPONENTS io)");
  listed["CMakeLists.txt"] = replace_all(listed["CMakeLists.txt"], "Threads::Threads", "Big::io");
  listed["deps/lib/cmake/Big/BigConfig.cmake"] = "foreach(part IN LISTS Big_FIND_COMPONENTS)\n  add_library(Big::${part} INTERFACE IMPORTED)\nendforeach()\n";
  listed["toyConfig.cmake"] = "include(CMakeFindDependencyMacro)\nif(\"net\" IN_LIST toy_FIND_COMPONENTS)\n  set(parts io)\n  find_dependency(Big COMPONENTS ${parts})\nendif()\n" + kConfig;
  c["dependency_components_in_a_list"] = {toy_with(listed), 0, {"[needs-components] target toy::net", "needs Big::io"}, {"Findings"}, {"--", "-DCMAKE_PREFIX_PATH=@SOURCE@/deps"}, {}};
  c["find_module_not_installed_in_function"] = {with_module, 1, {"[find-module-not-installed]", "cmake/FindOdd.cmake"}, {"package-broken"}, {}, {}};
  c["find_module_not_installed_in_function"].files["toyConfig.cmake"] =
      "function(toy_look)\n  find_package(Odd QUIET)\n  if(NOT Odd_FOUND)\n    set(toy_FOUND FALSE PARENT_SCOPE)\n    set(toy_NOT_FOUND_MESSAGE \"install it first\" PARENT_SCOPE)\n  endif()\n"
      "endfunction()\ntoy_look()\n" + kConfig;

  // Include folders with a version in their name.
  auto with_version = [&](const std::string& given, const std::string& more) {
    return toy_with({{"CMakeLists.txt", kHead + replace_all(kStatic, "INTERFACE:include>", "INTERFACE:" + given + ">") + replace_all(kInstall, "DESTINATION include)", "DESTINATION include/toy-1.0)") + kInstallConfig + more}});
  };
  c["healthy_version_folder"] = {with_version("include/toy-1.0", ""), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {"--headers"}, {}};
  c["version_folder_not_given"] = {with_version("include", ""), 0, {"Notes", "[headers-unreachable] #include <toy-1.0/toy/part.h>"}, {"Findings"}, {}, {}};
  c["documented_header_with_version"] = {with_version("include/toy-1.0", ""), 0, {"Notes", "[documented-header] #include <toy-1.0/toy/toy.h>"}, {"Findings"}, {}, {}};
  c["documented_header_with_version"].files["README.md"] = "    #include <toy-1.0/toy/toy.h>\n";
  c["header_that_no_target_gives"] = {with_version("include/toy-1.0", "install(FILES plug.h DESTINATION include/toy-plugins)\n"), 0,
                                      {"Notes", "[headers-unreachable] <prefix>/include/toy-plugins/plug.h"}, {"Findings"}, {}, {}};
  c["header_that_no_target_gives"].files["plug.h"] = "#pragma once\n";

  // --headers and a component with a macro and an include folder of its own.
  Files alone = with_net;
  alone["CMakeLists.txt"] = replace_all(alone["CMakeLists.txt"], "net PRIVATE $<$<COMPILE", "net PUBLIC $<$<COMPILE");
  c["headers_alone_component"] = {toy_with(alone), 0, {"[targets-not-loaded] toy::net"}, {"Findings", "header-not-standalone"}, {"--headers"}, {}};
  c["headers_alone_component_named"] = {toy_with(alone), 0, {"Nothing found in 2 targets."}, {"Not checked", "Notes"}, {"--headers", "--components", "net"}, {}};
  alone["include/toy/net.h"] += "std::vector<int> nets();\n";
  alone["net.cpp"] = "#include <vector>\n" + alone["net.cpp"];
  c["headers_alone_component_fails"] = {toy_with(alone), 1, {"[header-not-standalone] #include <toy/net.h>", "1 finding."}, {}, {"--headers"}, {}};

  // Config files that were made for the build folder. Their headers are not lost, they are only looked for there.
  auto by_hand = [&](const std::string& properties) {
    return toy_with({{"CMakeLists.txt", kHead + replace_all(no_export, kInstallConfig, "") + "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\ninstall(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                     {"toyConfig.cmake", ""},
                     {"toyConfig.cmake.in", "add_library(toy::toy INTERFACE IMPORTED)\nset_target_properties(toy::toy PROPERTIES " + properties + ")\n"}});
  };
  c["config_of_the_build_folder"] = {by_hand("INTERFACE_INCLUDE_DIRECTORIES \"@CMAKE_SOURCE_DIR@/include\""),
                                     1, {"[needs-author-tree] target toy::toy", "[leaked-path]", "[headers] installed headers"}, {"headers-unreachable"}, {}, {}};
  c["source_folder_in_an_option"] = {by_hand("INTERFACE_COMPILE_OPTIONS \"-I@CMAKE_SOURCE_DIR@/include\""),
                                     1, {"[leaked-path]", "1 finding."}, {"headers-unreachable"}, {}, {}};
  c["source_folder_in_a_variable"] = {by_hand("INTERFACE_COMPILE_FEATURES cxx_std_11"), 1, {"[leaked-path]", "[headers-unreachable]"}, {}, {}, {}};
  c["source_folder_in_a_variable"].files["toyConfig.cmake.in"] += "set(toy_SOURCE \"@CMAKE_SOURCE_DIR@\")\n";

  // Another package that the config file looks for in a certain place.
  const std::string an_ext = "if(NOT TARGET ext::ext)\n  add_library(ext::ext INTERFACE IMPORTED)\nendif()\n";
  auto with_ext = [&](const std::string& config, const std::string& more) {
    return toy_with({{"CMakeLists.txt", kHead + "find_package(ext REQUIRED)\n" + kStatic + "target_link_libraries(toy PUBLIC ext::ext)\n" + kInstall + more +
                                            "configure_file(toyConfig.cmake.in toyConfig.cmake @ONLY)\ninstall(FILES ${CMAKE_BINARY_DIR}/toyConfig.cmake DESTINATION lib/cmake/toy)\n"},
                     {"toyConfig.cmake", ""}, {"toyConfig.cmake.in", "include(CMakeFindDependencyMacro)\n" + config + kConfig}, {"ext/extConfig.cmake", an_ext}});
  };
  const std::string bundle = "install(DIRECTORY ${ext_DIR}/ DESTINATION lib/cmake/toy/ext)\n";
  c["dependency_at_a_full_path"] = {with_ext("set(ext_DIR \"@ext_DIR@\")\nfind_dependency(ext)\n", ""), 0, {"Notes", "[machine-path] <prefix>/lib/cmake/toy/toyConfig.cmake", "sets ext_DIR"}, {"Findings"},
                                    {"--", "-Dext_DIR=@SOURCE@/../ext"}, {}};
  c["dependency_at_a_full_path"].files["CMakeLists.txt"] = replace_all(c["dependency_at_a_full_path"].files["CMakeLists.txt"], "find_package(ext", "file(WRITE ${ext_DIR}/extConfig.cmake \"" + an_ext.substr(0, an_ext.size() - 1) + "\\n\")\nfind_package(ext");
  c["full_path_as_a_hint"] = {c["dependency_at_a_full_path"].files, 0, {"Nothing found in 1 target."}, {"Notes"}, {"--", "-Dext_DIR=@SOURCE@/../ext"}, {}};
  c["full_path_as_a_hint"].files["toyConfig.cmake.in"] = "include(CMakeFindDependencyMacro)\nset(toy_DATA_DIR \"/usr/share/toy\")\nfind_dependency(ext HINTS \"@ext_DIR@\")\n" + kConfig;
  c["dependency_in_own_folder"] = {with_ext("set(ext_DIR \"${CMAKE_CURRENT_LIST_DIR}/ext\")\nfind_dependency(ext)\n", bundle), 0, {"Notes", "[config-not-found] find_package(ext)", "package toy"},
                                   {"Findings", "machine-path"}, {"--", "-Dext_DIR=ext"}, {}};
  c["dependency_in_own_folder_included"] = {with_ext("include(\"${CMAKE_CURRENT_LIST_DIR}/ext/extConfig.cmake\")\n", bundle), 0, {"Notes", "[config-not-found] find_package(ext)"}, {"Findings"},
                                            {"--", "-Dext_DIR=ext"}, {}};
  // cmake --install leaves out a component whose rules say EXCLUDE_FROM_ALL.
  const std::string left_out = " COMPONENT dev EXCLUDE_FROM_ALL)", all_headers = "install(DIRECTORY include/ DESTINATION include)";
  c["component_left_out"] = {toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, all_headers, "install(DIRECTORY include/ DESTINATION include" + left_out)}}),
                             1, {"[wrong-include-dir] target toy::toy", "[component-not-installed] dev", "1 finding. 2 things not checked."}, {}, {}, {}};
  c["component_with_everything_left_out"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_library(toy STATIC toy.cpp)\ninclude_directories(include)\ninstall(DIRECTORY include/ DESTINATION include" + left_out + "\n"}}),
      2, {"wrote no files", "component dev"}, {}, {}, {}};
  c["component_with_a_header_left_out"] = {
      toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, all_headers, "install(DIRECTORY include/ DESTINATION include PATTERN plugin.h EXCLUDE)\ninstall(FILES include/toy/plugin.h DESTINATION include/toy" + left_out)},
                {"include/toy/plugin.h", "#pragma once\n"}}),
      0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  // Such a header is no reason to say nothing about another one.
  c["component_next_to_a_forgotten_header"] = {
      toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic + kInstall + kInstallConfig, all_headers, "install(DIRECTORY include/ DESTINATION include PATTERN plugin.h EXCLUDE PATTERN lost.h EXCLUDE)\ninstall(FILES include/toy/plugin.h DESTINATION include/toy" + left_out)},
                {"include/toy/plugin.h", "#pragma once\n"}, {"include/toy/lost.h", "#pragma once\n"}, {"include/toy/a.h", "#pragma once\n"}, {"include/toy/b.h", "#pragma once\n"}}),
      0, {"[left-behind] <source>/include/toy", "lost.h was not"}, {"plugin.h", "Not checked"}, {}, {}};
  c["dependency_in_own_folder_by_prefix_path"] = {with_ext("list(APPEND CMAKE_PREFIX_PATH \"${CMAKE_CURRENT_LIST_DIR}/deps\")\nfind_dependency(ext)\n", replace_all(bundle, "toy/ext", "toy/deps/ext")), 0,
                                                  {"Notes", "[config-not-found] find_package(ext)"}, {"Findings"}, {"--", "-Dext_DIR=ext"}, {}};
  c["dependency_in_own_folder_asks_for_component"] = {with_ext("if(NOT toy_FIND_COMPONENTS)\n  message(FATAL_ERROR \"name a component\")\nendif()\nset(ext_DIR \"${CMAKE_CURRENT_LIST_DIR}/ext\")\nfind_dependency(ext)\n", bundle), 0,
                                                      {"Notes", "[config-not-found] find_package(ext)", "[needs-components]"}, {"Findings"}, {"--", "-Dext_DIR=ext"}, {}};
  // The library was built with a copy in another place. Consumers have the installed one.
  c["dependency_installed_too"] = {with_ext("find_dependency(ext)\n", replace_all(bundle, "cmake/toy/ext", "cmake/ext")), 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {"--", "-Dext_DIR=ext"}, {}};
  // The package brings version 2.0 along and asks for 3.0.
  const std::string is_2_0 = "set(PACKAGE_VERSION 2.0)\nif(PACKAGE_FIND_VERSION VERSION_GREATER 2.0)\n  set(PACKAGE_VERSION_COMPATIBLE FALSE)\nelse()\n  set(PACKAGE_VERSION_COMPATIBLE TRUE)\nendif()\n";
  c["dependency_brought_along_too_old"] = {with_ext("find_dependency(ext 3.0)\n", replace_all(bundle, "cmake/toy/ext", "cmake/ext")), 1,
                                           {"[package-broken] find_package(toy)", "<prefix>/lib/cmake/ext/extConfig.cmake", "1 finding."}, {"dependency-not-here", "config-not-found"}, {"--", "-Dext_DIR=ext"}, {}};
  c["dependency_in_own_folder_too_old"] = {with_ext("set(ext_DIR \"${CMAKE_CURRENT_LIST_DIR}/ext\")\nfind_dependency(ext 3.0)\n", bundle), 1,
                                           {"[package-broken] find_package(toy)", "1 finding.", "Notes", "[config-not-found] find_package(ext)"}, {"dependency-not-here"}, {"--", "-Dext_DIR=ext"}, {}};
  for (const char* name : {"dependency_brought_along_too_old", "dependency_in_own_folder_too_old"}) c[name].files["ext/extConfigVersion.cmake"] = is_2_0;
  c["dependency_in_own_folder_with_version"] = {c["dependency_in_own_folder_too_old"].files, 0, {"Notes", "[config-not-found] find_package(ext)"}, {"Findings", "Not checked"}, {"--", "-Dext_DIR=ext"}, {}};
  c["dependency_in_own_folder_with_version"].files["toyConfig.cmake.in"] = replace_all(c["dependency_in_own_folder_too_old"].files["toyConfig.cmake.in"], "ext 3.0", "ext 1.5");
  c["dependency_in_own_folder_not_loaded"] = {with_ext("find_package(ext QUIET)\nif(NOT TARGET ext::ext)\n  " + an_ext + "endif()\n", bundle), 1, {"Findings", "[config-not-found] find_package(ext)"}, {},
                                              {"--", "-Dext_DIR=ext"}, {}};

  // A header of a component that was not asked for. toy uses it inside, and net gives its dependency to consumers.
  const std::string dep = "file(WRITE ${EXT}/include/ext.h \"#pragma once\\n\")\nadd_library(dep::dep INTERFACE IMPORTED)\nset_target_properties(dep::dep PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${EXT}/include)\n";
  const std::string shared_toy = replace_all(kStatic, "STATIC", "SHARED"), net_gives_dep = "add_library(net INTERFACE)\ntarget_link_libraries(net INTERFACE dep::dep)\ntarget_link_libraries(toy PRIVATE net)\n";
  const std::vector<std::string> ext_there{"--", "-DEXT=@SOURCE@/../ext"};
  c["component_header_used_inside"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\n" + dep + shared_toy + net_gives_dep + net_set}, {"toyConfig.cmake", on_request},
                {"toy.cpp", "#include <toy/toy.h>\n#include <toy/net.h>\nint toy() { return 1; }\n"}, {"include/toy/net.h", asks}}),
      0, {"[external-header] ext.h", "[targets-not-loaded] toy::net"}, {"Findings"}, ext_there, {}};
  // The header has the name of the target that consumers get, so net is no excuse.
  c["own_header_next_to_a_component"] = {c["component_header_used_inside"].files, 1, {"[missing-header] #include <toy/toy.h>", "ext/include, but"}, {"external-header"}, ext_there, {}};
  c["own_header_next_to_a_component"].files["include/toy/toy.h"] = "#pragma once\n#include <toy/net.h>\nint toy();\n";

  // The toolchain file and the user name another copy of a package that the library installs too.
  const std::string both = replace_all(bundle, "cmake/toy/ext", "cmake/ext");
  for (const auto& [name, line] : {std::pair<std::string, std::string>{"toolchain_names_a_dependency", ")\n"}, {"toolchain_names_a_dependency_in_cache", " CACHE PATH \"\")\n"}}) {
    c[name] = {with_ext("find_dependency(ext)\n", both), 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {"--", "-DCMAKE_TOOLCHAIN_FILE=chain.cmake"}, {}};
    c[name].files["chain.cmake"] = "set(ext_DIR \"${CMAKE_CURRENT_LIST_DIR}/ext\"" + line;
  }

  c["prefix_other_copy_named"] = {with_ext("find_dependency(ext)\n", both), 0, {}, {}, {}, {}};

  // The package asks for the package next to it only if a component is named, or too late.
  c["bundled_dependency_of_a_component"] = {with_ext("if(toy_FIND_COMPONENTS)\n  find_dependency(ext)\nendif()\n", ""), 0,
                                            {"[needs-components] find_package(toy)", "built a consumer for ext::ext"}, {"Findings"}, {}, {}};
  const std::string part = "cmake_minimum_required(VERSION 3.20)\nproject(ext LANGUAGES CXX)\nadd_library(ext INTERFACE)\nadd_library(ext::ext ALIAS ext)\ninstall(TARGETS ext EXPORT extTargets)\n"
                           "install(EXPORT extTargets NAMESPACE ext:: DESTINATION lib/cmake/ext)\ninstall(FILES extConfig.cmake DESTINATION lib/cmake/ext)\n";
  Files& with_part = c["bundled_dependency_of_a_component"].files;
  with_part["CMakeLists.txt"] = kHead + "add_subdirectory(ext)\n" + kStatic + "target_link_libraries(toy PUBLIC ext::ext)\n" + kInstall + kInstallConfig;
  with_part["toyConfig.cmake"] = replace_all(with_part["toyConfig.cmake.in"], "@", "");
  with_part["ext/CMakeLists.txt"] = part;
  with_part["ext/extConfig.cmake"] = "include(\"${CMAKE_CURRENT_LIST_DIR}/extTargets.cmake\")\n";
  c["bundled_dependency_under_a_condition"] = c["bundled_dependency_of_a_component"];
  c["bundled_dependency_under_a_condition"].files["toyConfig.cmake"] = replace_all(with_part["toyConfig.cmake"], "toy_FIND_COMPONENTS", "TOY_WITH_EXT");
  c["bundled_dependency_under_a_condition"].exit_code = 1;
  c["bundled_dependency_under_a_condition"].expect = {"[forgotten-dependency] find_package(toy)", "looks for package ext only under a condition"};
  c["bundled_dependency_under_a_condition"].reject = {"probably missing"};

  c["bundled_dependency_too_late"] = c["bundled_dependency_under_a_condition"];
  c["bundled_dependency_too_late"].files["toyConfig.cmake"] = kConfig + "include(CMakeFindDependencyMacro)\nfind_dependency(ext)\n";
  c["bundled_dependency_too_late"].expect = {"[forgotten-dependency] find_package(toy)", "looks for package ext too late"};

  // Projects in subfolders that install their own headers.
  auto sub = [](const std::string& name, const std::string& headers) {
    return "cmake_minimum_required(VERSION 3.20)\nproject(" + name + " LANGUAGES CXX)\n" + replace_all(kStatic, "toy.cpp", name + ".cpp") + headers;
  };
  auto with_subs = [&](const std::string& a_headers) {
    Files f = toy_with({{"CMakeLists.txt", kHead + "add_subdirectory(one)\nadd_subdirectory(two)\n" + kStatic + "target_link_libraries(toy PUBLIC one two)\n" + kInstall + kInstallConfig}});
    for (const std::string n : {"one", "two"}) {
      f[n + "/CMakeLists.txt"] = replace_all(replace_all(sub(n, n == "one" ? a_headers : all_headers + "\n"), "(toy ", "(" + n + " "), "TARGETS toy", "TARGETS " + n);
      f[n + "/" + n + ".cpp"] = "#include <toy/" + n + "/" + n + ".h>\nint " + n + "() { return 1; }\n";
      f[n + "/include/toy/" + n + "/" + n + ".h"] = "#pragma once\n#include \"version.h\"\nint " + n + "();\n";
      f[n + "/include/toy/" + n + "/version.h"] = "#define VERSION_OF_" + n + " 1\n";
    }
    return f;
  };
  c["healthy_subfolder_projects"] = {with_subs(all_headers + "\n"), 0, {"Nothing found in 3 targets."}, {"Notes", "Not checked"}, {}, {}};
  c["header_of_a_subfolder_has_namesake"] = {with_subs("install(FILES include/toy/one/one.h DESTINATION include/toy/one)\n"), 1,
                                             {"[missing-header] #include <toy/one/one.h>", "<source>/one/include/toy/one/version.h but was not installed", "1 finding."}, {"does not match"}, {}, {}};
  c["header_installed_in_another_folder"] = {with_subs("install(FILES include/toy/one/one.h include/toy/one/parts/one_part.h include/toy/one/version.h DESTINATION include/toy/one)\n"), 1,
                                             {"[missing-header]", "one.h:2 asks for \"parts/one_part.h\". The file is installed as <prefix>/include/toy/one/one_part.h"}, {}, {}, {}};
  c["header_installed_in_another_folder"].files["one/include/toy/one/one.h"] = "#pragma once\n#include \"parts/one_part.h\"\nint one();\n";
  c["header_installed_in_another_folder"].files["one/include/toy/one/parts/one_part.h"] = "#define ONE_PART 1\n";
  c["subfolder_installs_no_header"] = {with_subs(""), 0, {"Notes", "[left-behind] <source>/one/include", "target toy::one"}, {"Findings"}, {}, {}};
  // An archive that only the linker needs. Its headers are nobody's business.
  c["subfolder_only_for_the_linker"] = {with_subs(""), 0, {"Nothing found in 3 targets."}, {"Notes"}, {}, {}};
  c["subfolder_only_for_the_linker"].files["CMakeLists.txt"] = replace_all(c["subfolder_only_for_the_linker"].files["CMakeLists.txt"], "PUBLIC one two)", "PUBLIC two PRIVATE one)");
  c["readme_of_a_subfolder"] = {with_subs("install(FILES include/toy/one/one.h include/toy/one/version.h DESTINATION include/toy/one)\n"), 0,
                                {"Notes", "[documented-header] #include <toy/one/more.h>", "<source>/one/README.md"}, {"Findings"}, {}, {}};
  for (const char* h : {"more", "other"}) c["readme_of_a_subfolder"].files["one/include/toy/one/" + std::string(h) + ".h"] = "#pragma once\n";
  c["readme_of_a_subfolder"].files["one/README.md"] = "Write `#include <toy/one/more.h>` first.\n";

  // Components that are packages of their own: toy looks for toy_core and toy_net.
  auto with_parts = [](const std::string& config, const std::string& folder, const std::string& net_config, const std::string& more = "") {
    auto part = [&](const std::string& n, const std::string& link) {
      return "add_library(" + n + " STATIC " + n + ".cpp)\ntarget_include_directories(" + n + " PUBLIC $<INSTALL_INTERFACE:include>)\n" + link + "install(TARGETS " + n + " EXPORT " + n +
             ")\ninstall(EXPORT " + n + " NAMESPACE " + n + ":: DESTINATION " + folder + n + ")\ninstall(FILES " + n + "Config.cmake DESTINATION " + folder + n + ")\n";
    };
    return Files{{"CMakeLists.txt", kHead + part("toy_core", "") + more + part("toy_net", "target_link_libraries(toy_net PUBLIC $<INSTALL_INTERFACE:toy_core::toy_core>)\n") +
                                        "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig},
                 {"toyConfig.cmake", "include(CMakeFindDependencyMacro)\n" + config},
                 {"toy_coreConfig.cmake", "include(\"${CMAKE_CURRENT_LIST_DIR}/toy_core.cmake\")\n"},
                 {"toy_netConfig.cmake", net_config + "include(\"${CMAKE_CURRENT_LIST_DIR}/toy_net.cmake\")\n"},
                 {"toy.cpp", ""}, {"toy_core.cpp", "int toy_core() { return 1; }\n"}, {"toy_net.cpp", "int toy_net() { return 2; }\n"},
                 {"include/toy.h", "#pragma once\nint toy_core();\nint toy_net();\n"}};
  };
  const std::string by_default = "if(NOT toy_FIND_COMPONENTS)\n  set(toy_FIND_COMPONENTS core net)\nendif()\n", beside = "lib/cmake/", below = "lib/cmake/toy/parts/";
  const std::string each = "foreach(c IN LISTS toy_FIND_COMPONENTS)\n  find_dependency(toy_${c})\nendforeach()\n";
  const std::string needs_core = "include(CMakeFindDependencyMacro)\nfind_dependency(toy_core)\n";
  // toy knows that net needs core, and where the parts are.
  const std::string with_order = "set(_needs_net core)\nforeach(c IN LISTS toy_FIND_COMPONENTS)\n  foreach(n IN LISTS _needs_${c} ITEMS ${c})\n"
                                 "    find_dependency(toy_${n} PATHS \"${CMAKE_CURRENT_LIST_DIR}/parts/toy_${n}\")\n  endforeach()\nendforeach()\n";
  c["healthy_parts"] = {with_parts(by_default + each, beside, needs_core), 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_parts_named"] = {with_parts(each, beside, needs_core), 0, {"Nothing found in 2 targets."}, {"Notes", "Not checked"}, {"--components", "net"}, {}};
  c["part_forgets_another"] = {with_parts(by_default + each, beside, ""), 1, {"[forgotten-dependency] target toy_net::toy_net", "a find_dependency(toy_core) call", "1 finding."}, {}, {}, {}};
  c["part_works_by_way_of_toy"] = {with_parts(with_order, beside, ""), 0,
                                   {"Notes", "[forgotten-dependency] target toy_net::toy_net", "It works by way of package toy with the component net."}, {"Findings", "undefined-symbols"}, {}, {}};
  c["parts_in_folder_of_toy"] = {with_parts(with_order, below, ""), 0, {"Notes", "[config-not-found] find_package(toy_net)", "by way of package toy with the component net."}, {"Findings"}, {}, {}};
  // All config files in one folder.
  const std::string in_place = replace_all(each, "toy_${c}", "toy_${c} PATHS \"${CMAKE_CURRENT_LIST_DIR}\"");
  c["part_looks_in_wrong_folder"] = {with_parts(in_place, "lib/cmake/toy/", replace_all(needs_core, "toy_core", "toy_core PATHS \"${CMAKE_CURRENT_LIST_DIR}\"")), 1,
                                     {"[package-broken] find_package(toy_net)", "asks for package toy_core, which is installed as <prefix>/lib/cmake/toy/toy_core/toy_coreConfig.cmake."}, {"dependency-not-here"}, {}, {}};
  c["parts_beside_toy"] = {c["part_looks_in_wrong_folder"].files, 0,
                           {"[config-not-found] find_package(toy_core)", "[config-not-found] find_package(toy_net)", "Nothing found in 2 targets."}, {"Findings", "config-file"}, {}, {}};
  for (const char* n : {"/toy_core)", "/toy_net)"})
    c["parts_beside_toy"].files["CMakeLists.txt"] = replace_all(c["parts_beside_toy"].files["CMakeLists.txt"], "lib/cmake/toy" + std::string(n), "lib/cmake/toy)");
  c["parts_in_folder_always_loaded"] = {with_parts(by_default + with_order, below, ""), 0, {"[config-not-found] find_package(toy_net)", "Consumers get it only by way of that package."}, {"Findings"}, {}, {}};
  c["part_named_in_a_condition"] = {with_parts("if(\"net\" IN_LIST toy_FIND_COMPONENTS)\n  find_dependency(toy_core PATHS \"${CMAKE_CURRENT_LIST_DIR}/parts\")\n"
                                               "  find_dependency(toy_net PATHS \"${CMAKE_CURRENT_LIST_DIR}/parts\")\nendif()\n", below, ""), 0,
                                    {"[config-not-found] find_package(toy_net)", "[forgotten-dependency] target toy_net::toy_net", "with the component net"}, {"Findings"}, {}, {}};
  c["parts_in_folder_not_found"] = {with_parts(replace_all(with_order, "/parts/", "/part/"), below, ""), 1, {"[config-not-found] find_package(toy_core)", "sets HINTS"}, {}, {}, {}};
  c["part_misspelled"] = {with_parts(by_default + replace_all(each, "toy_${c}", "toy-${c}"), beside, needs_core), 1,
                          {"[package-broken] find_package(toy)", "asks for package toy-core.", "is called toy_core", "1 finding."}, {"dependency-not-here"}, {}, {}};
  c["part_left_behind"] = {with_parts(by_default + each, beside, needs_core, "option(TOY_NET \"\" OFF)\nif(NOT TOY_NET)\n  install(DIRECTORY include/ DESTINATION include)\n  " + kInstallConfig + "  return()\nendif()\n"), 1,
                           {"[package-broken] find_package(toy)", "asks for package toy_net. The source has <source>/toy_netConfig.cmake for it, but it was not installed."}, {"dependency-not-here"}, {}, {}};
  c["part_named_left_behind"] = {c["part_left_behind"].files, 0, {"[component-not-found] find_package(toy)", "components net. It looks for package toy_net, which was not installed."}, {"Findings"}, {"--components", "net"}, {}};
  c["part_named_left_behind"].files["toyConfig.cmake"] = "include(CMakeFindDependencyMacro)\n" + each;
  c["foreign_package_with_similar_name"] = {toy_with({{"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(toyota)\n" + kConfig}, {"toyota/toyotaConfig.cmake", "#\n"}}), 2,
                                            {"[dependency-not-here] find_package(toy)", "asks for package toyota"}, {"Findings"}, {}, {}};

  // pkg-config files next to the CMake package.
  const std::string pc = "prefix=${pcfiledir}/../..\nName: toy\nVersion: 1\n";
  auto with_pc = [&](const std::string& lines) {
    return toy_with({{"CMakeLists.txt", kHead + "configure_file(toy.pc.in toy.pc @ONLY)\n" + kStatic + kInstall + kInstallConfig + "install(FILES ${CMAKE_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)\n"},
                     {"toy.pc.in", pc + lines}});
  };
  c["healthy_pc_file"] = {with_pc("Description: old path @CMAKE_INSTALL_PREFIX@\nLibs: -L${prefix}/lib -ltoy\nCflags: -I${prefix}/include\n"), 0, {"Nothing found"}, {"Notes", "Not checked"}, {}, {}};
  c["paths_in_pc_flags"] = {with_pc("Description: a toy\nCFlags: -I@CMAKE_SOURCE_DIR@/include\nLibs: -ltoy \\\n  -L@CMAKE_BINARY_DIR@\n"), 1,
                            {"[leaked-path] <prefix>/lib/pkgconfig/toy.pc:5", "[leaked-path] <prefix>/lib/pkgconfig/toy.pc:7", "2 findings."}, {}, {}, {}};
  c["paths_in_pc_description"] = {with_pc("Description: a toy, made with -DN=1 \\\n  in @CMAKE_BINARY_DIR@\nURL: https://example.invalid/?from=@CMAKE_SOURCE_DIR@\nLibs: -ltoy\n"), 0,
                                  {"Notes", "[leaked-path]"}, {"Findings"}, {}, {}};
  const std::string no_module = "message(FATAL_ERROR \"The following required packages were not found:\\n\\n - toy\\n\")\n";
  c["pc_file_needs_another"] = {toy_with({{"toyConfig.cmake", "message(STATUS \"  Package 'nosuch', required by 'toy', not found\")\n" + no_module}}), 2,
                                {"[dependency-not-here] find_package(toy)", "asks for package nosuch, and"}, {"Findings"}, {}, {}};
  c["pc_file_left_behind"] = {toy_with({{"toyConfig.cmake", no_module}, {"toy.pc.in", pc}}), 1, {"[package-broken] find_package(toy)", "asks pkg-config for toy. <source>/toy.pc.in was not installed."}, {"another one"}, {}, {}};
  c["pc_file_in_wrong_folder"] = {with_pc(""), 1, {"[package-broken] find_package(toy)", "toy.pc is not where pkg-config looks"}, {}, {}, {}};
  c["pc_file_in_wrong_folder"].files["toyConfig.cmake"] = no_module;
  c["pc_file_in_wrong_folder"].files["CMakeLists.txt"] = replace_all(c["pc_file_in_wrong_folder"].files["CMakeLists.txt"], "lib/pkgconfig", "lib/cmake/toy");

  // Another project builds the library with ExternalProject.
  auto wrapped = [](const Files& library, const std::string& folder) {
    Files f{{"CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(all LANGUAGES CXX)\ninclude(ExternalProject)\nExternalProject_Add(inner SOURCE_DIR ${CMAKE_SOURCE_DIR}/" + folder +
                                   "\n  CMAKE_ARGS -DCMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DEXT=${EXT})\n"},
            {"toy.cpp", ""}};
    for (const auto& [name, text] : library) f[folder + "/" + name] = text;
    return f;
  };
  c["healthy_external_project"] = {wrapped(toy(), "toy"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["external_project_header_missing"] = {wrapped(c["missing_header"].files, "external/toy"), 1, {"[missing-header] #include <toy/toy.h>", "<source>/external/toy/include/toy/part.h"}, {"belongs to a dependency"}, {}, {}};
  c["external_project_macro_forgotten"] = {
      wrapped(toy_with({{"CMakeLists.txt", kHead + kStatic + "target_compile_definitions(toy PRIVATE TOY_N=3)\n" + kInstall + kInstallConfig}, {"include/toy/part.h", "#pragma once\nextern int parts[TOY_N];\n"}}), "toy"), 1,
      {"[needs-author-flags] #include <toy/toy.h>", "-DTOY_N=3"}, {}, {}, {}};
  c["external_project_private_dependency"] = {
      wrapped(toy_with({{"CMakeLists.txt", kHead + kStatic + "target_include_directories(toy PRIVATE ${EXT}/include)\n" + kInstall + kInstallConfig}, {"include/toy/part.h", "#pragma once\n#include <ext.h>\n"}}), "toy"), 1,
      {"[missing-header]", "/ext/include, but the package does not give consumers that folder"}, {"external-header"}, {"--", "-DEXT=@SOURCE@/../ext"}, {}};
  c["external_project_private_dependency"].files["../ext/include/ext.h"] = "#define EXT 1\n";

  // C libraries. The other small programs are C++, and C++ has a few things by itself.
  auto c_library = [](const std::string& body, const std::string& header, const std::string& more = "") {
    return toy_with({{"CMakeLists.txt", kHead + "enable_language(C)\n" + replace_all(kStatic, "toy.cpp", "toy.c") + more + kInstall + kInstallConfig},
                     {"toy.c", body},
                     {"include/toy/toy.h", "#pragma once\n#ifdef __cplusplus\nextern \"C\" {\n#endif\nint toy(void);\n" + header + "#ifdef __cplusplus\n}\n#endif\n"}});
  };
  const std::string needs_libm = "#include <math.h>\n#include <toy/toy.h>\nint toy(void) { volatile double x = 2; return (int)pow(x, x); }\n", plain = "#include <toy/toy.h>\nint toy(void) { return 1; }\n";
  c["healthy_c_library"] = {c_library(needs_libm, "", "if(UNIX)\n  target_link_libraries(toy PRIVATE m)\nendif()\n"), 0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, {"--headers"}, {}};
  c["c_library_lacks_libm"] = {c_library(needs_libm, ""), 1, {"[undefined-symbols] target toy::toy", "a C program that links to it lacks 1 symbol.", "> pow"}, {}, {}, {}};
  c["c_header_lacks_macro"] = {c_library(plain, "#ifdef __cplusplus\n#define TOY_N 1\n#endif\nextern int toy_all[TOY_N];\n", "target_compile_definitions(toy PRIVATE $<$<COMPILE_LANGUAGE:C>:TOY_N=1>)\n"), 1,
                               {"[needs-author-flags] #include <toy/toy.h>", "as C only with -DTOY_N=1"}, {}, {}, {}};
  // wchar_t is a keyword of C++ only. bool is one of C23 too, which is what GCC 15 takes.
  c["c_header_lacks_include"] = {c_library("#include <stddef.h>\n" + plain, "const wchar_t *toy_name(void);\n"), 1,
                                 {"[header-not-standalone] #include <toy/toy.h>", "in a C file, although it does in C++"}, {}, {"--headers"}, {}};
  const std::string made_by_hand = "get_filename_component(root \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\nadd_library(toy::toy STATIC IMPORTED)\n"
                              "set_target_properties(toy::toy PROPERTIES IMPORTED_LOCATION \"${root}/lib/libtoy.a\" INTERFACE_INCLUDE_DIRECTORIES \"${root}/include\")\n";
  c["c_header_of_cpp_library"] = {c_library("", ""), 0, {"Notes", "[undefined-symbols] target toy::toy", "C programs can include <prefix>/include/toy/toy.h"}, {"Findings"}, {}, {}};
  c["c_header_of_cpp_library"].files["toy.cpp"] = "#include <toy/toy.h>\nstatic volatile int failed;\nint toy(void) {\n  if (failed) throw 1;\n  return 1;\n}\n";
  c["c_header_of_cpp_library"].files["toyConfig.cmake"] = made_by_hand;
  c["c_header_of_cpp_library"].files["CMakeLists.txt"] = kHead + kStatic + kInstall + kInstallConfig;
  // The header declares toy(). That is no hook if the library itself has it.
  c["c_part_left_behind"] = {c_library(plain, "", "add_library(wrap STATIC wrap.cpp)\ntarget_link_libraries(wrap PRIVATE $<BUILD_INTERFACE:toy>)\n"
                                                  "target_include_directories(wrap PUBLIC $<INSTALL_INTERFACE:include>)\ninstall(TARGETS wrap EXPORT toyTargets)\n"), 1,
                             {"[undefined-symbols] target toy::wrap", "> toy"}, {"expects the program"}, {}, {}};
  c["c_part_left_behind"].files["wrap.cpp"] = "#include <toy/toy.h>\nint wrap() { return toy(); }\n";
  c["c_part_left_behind"].files["CMakeLists.txt"] = replace_all(c["c_part_left_behind"].files["CMakeLists.txt"], "install(TARGETS toy EXPORT toyTargets)\n", "");
  c["hook_in_a_sample"] = {c_library("#include <toy/toy.h>\nint toy(void) { return toy_hook(); }\n", "int toy_hook(void);\n", "add_library(sample STATIC sample.c)\ntarget_link_libraries(sample toy)\n"), 0,
                           {"[undefined-symbols] target toy::toy", "expects the program"}, {"Findings"}, {}, {}};
  c["hook_in_a_sample"].files["sample.c"] = "#include <toy/toy.h>\nint toy_hook(void) { return 1; }\n";

  // Config files that work like a find module.
  const std::string search = "find_path(TOY_INCLUDE_DIR toy/toy.h)\nfind_library(TOY_LIBRARY toy)\n", set_variables = "set(TOY_LIBRARIES \"${TOY_LIBRARY}\")\nset(TOY_INCLUDE_DIRS \"${TOY_INCLUDE_DIR}\")\n";
  auto standard = [](const std::string& more) { return "include(FindPackageHandleStandardArgs)\nfind_package_handle_standard_args(toy REQUIRED_VARS TOY_LIBRARY TOY_INCLUDE_DIR " + more + ")\n"; };
  auto without_targets = [](const std::string& config, const std::string& more = "", const Files& changes = {}) {
    Files f = toy_with({{"CMakeLists.txt", replace_all(kHead + kStatic, " EXPORT toyTargets", "") + more + "install(DIRECTORY include/ DESTINATION include)\n" + kInstallConfig}, {"toyConfig.cmake", config}});
    for (const auto& [name, text] : changes) f[name] = text;
    return f;
  };
  c["healthy_variables"] = {without_targets(search + standard("") + set_variables), 0, {"built a consumer for TOY_LIBRARIES (package toy)", "Nothing found in 1 target."}, {"Notes", "Not checked"}, {}, {}};
  c["healthy_variable_for_headers"] = {without_targets("get_filename_component(root \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\nset(toy_INCLUDE_DIRS \"${root}/include\" \"${root}/include/old\")\n"), 0,
                                       {"built a consumer for toy_INCLUDE_DIRS"}, {"Findings", "Not checked"}, {}, {}};
  c["variables_and_missing_header"] = {without_targets(search + standard("") + set_variables), 1, {"[missing-header]", "asks for \"part.h\""}, {}, {}, {}};
  c["variables_and_missing_header"].files["CMakeLists.txt"] = replace_all(c["variables_and_missing_header"].files["CMakeLists.txt"], "DESTINATION include)", "DESTINATION include PATTERN part.h EXCLUDE)");
  c["variables_and_private_library"] = {without_targets(search + standard("") + set_variables, "add_library(priv STATIC priv.cpp)\ntarget_link_libraries(toy PRIVATE priv)\n",
                                                        {{"priv.cpp", "int priv() { return 1; }\n"}, {"toy.cpp", "int priv();\nint toy() { return priv(); }\n"}}), 1,
                                        {"[undefined-symbols] target TOY_LIBRARIES", "> priv()"}, {}, {}, {}};
  c["variable_with_bare_name"] = {without_targets("set(toy_LIBRARIES toy)\n"), 1, {"[library-not-found] target toy_LIBRARIES"}, {}, {}, {}};
  c["search_for_foreign_library"] = {without_targets("find_library(EXT_LIBRARY nosuchlib)\n" + search + standard("EXT_LIBRARY")), 2,
                                     {"[dependency-not-here] find_package(toy)", "looks for nosuchlib, which CMake does not find"}, {"Findings"}, {}, {}};
  // toy is a library around another one with a shorter name.
  c["search_for_wrapped_library"] = {without_targets("find_library(NO_LIBRARY nosuchli)\n" + replace_all(search, "TOY_LIBRARY toy", "TOY_LIBRARY nosuchlibx") + standard("NO_LIBRARY"), "set_target_properties(toy PROPERTIES OUTPUT_NAME nosuchlibx)\n"), 2,
                                     {"[dependency-not-here] find_package(toy)", "looks for nosuchli, which CMake does not find"}, {"Findings", "The installed library is"}, {}, {}};
  c["search_misspelled"] = {without_targets(replace_all(search, "TOY_LIBRARY toy", "TOY_LIBRARY toyy") + standard("")), 1, {"[package-broken] find_package(toy)", "calls find_library(TOY_LIBRARY) for toyy", "The installed library is <prefix>/lib/"}, {}, {}, {}};
  c["search_for_library_left_behind"] = {without_targets("find_library(EXTRA_LIBRARY extra)\n" + search + standard("EXTRA_LIBRARY"), "add_library(extra STATIC extra.cpp)\n", {{"extra.cpp", "int extra() { return 1; }\n"}}), 1,
                                         {"[package-broken] find_package(toy)", "calls find_library(EXTRA_LIBRARY) for extra", "and it was not installed"}, {}, {}, {}};
  c["search_refuses_component"] = {without_targets("if(core IN_LIST toy_FIND_COMPONENTS)\n  set(toy_core_FOUND 1)\nendif()\n" + search + standard("HANDLE_COMPONENTS") + set_variables), 2, {"[component-not-found] find_package(toy)", "components gui"}, {"Findings"}, {"--components", "gui"}, {}};
  c["search_result_not_checked"] = {without_targets("find_library(EXT_LIBRARY nosuchlib)\n" + search + "add_library(toy::toy INTERFACE IMPORTED)\nset_target_properties(toy::toy PROPERTIES INTERFACE_LINK_LIBRARIES \"${TOY_LIBRARY};${EXT_LIBRARY}\" "
                                                    "INTERFACE_INCLUDE_DIRECTORIES \"${TOY_INCLUDE_DIR}\")\n"), 2, {"[dependency-not-here] target toy::toy", "find_library() in the package"}, {"Findings"}, {}, {}};
  // The source as a part of another project.
  const std::string alias = "add_library(toy::toy ALIAS toy)\n", as_part = "--subproject";
  auto sub_lib = [&](const std::string& before, const std::string& after) {
    return Files{{"CMakeLists.txt", kHead + before + after + kInstall + kInstallConfig}};
  };
  const std::vector<std::string> also{as_part}, only_that{"--subproject-only"};
  const std::string kOther = "== subproject build ==";

  c["subproject_healthy"] = {toy_with(sub_lib("", kStatic + alias)), 0, {"== installed build ==", kOther, "built a consumer for toy::toy", "Nothing found in 1 target."},
                             {"Notes", "Not checked"}, also, {}};
  c["subproject_source_dir"] = {
      toy_with(sub_lib("", replace_all(kStatic, "CMAKE_CURRENT_SOURCE_DIR", "CMAKE_SOURCE_DIR") + alias)), 1,
      {"[subproject-target] toy::toy", "CMakeLists.txt:4 uses CMAKE_SOURCE_DIR", "PROJECT_SOURCE_DIR stays with the library"}, {}, also, {}};
  c["subproject_module_path"] = {
      toy_with({{"CMakeLists.txt", kHead + "include(${CMAKE_SOURCE_DIR}/cmake/more.cmake)\n" + kStatic + alias + kInstall + kInstallConfig}, {"cmake/more.cmake", "set(MORE 1)\n"}}), 1,
      {"[subproject-configure]", "uses CMAKE_SOURCE_DIR", "NO consumer builds for toy::toy"}, {}, also, {}};
  const std::string installed_only = "add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<INSTALL_INTERFACE:include>)\ninstall(TARGETS toy EXPORT toyTargets)\n";
  c["subproject_include_directories"] = {
      toy_with(sub_lib("include_directories(include)\n", installed_only + alias)), 1,
      {"[subproject-header] #include <toy/toy.h>", "works in the library's own build"}, {"[headers-unreachable]"}, also, {}};
  c["subproject_private_folder"] = {
      toy_with(sub_lib("", installed_only + "target_include_directories(toy PRIVATE include)\n" + alias)), 1,
      {"[headers-unreachable] toy::toy", "so <toy/part.h> is not found", "<source>/include"}, {}, also, {}};
  c["subproject_header_only_forgets"] = {
      toy_with(sub_lib("", "add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\ninstall(TARGETS toy EXPORT toyTargets)\n" + alias)), 1,
      {"[headers-unreachable] toy::toy", "INTERFACE"}, {}, also, {}};
  c["subproject_part_without_headers"] = {
      toy_with({{"CMakeLists.txt", kHead + kStatic + alias + "add_library(part STATIC part.cpp)\ntarget_include_directories(part PRIVATE include)\nadd_library(toy::part ALIAS part)\n"}, {"part.cpp", "#include <toy/toy.h>\nint part() { return 2; }\n"}}), 0,
      {"Nothing found in 2 targets."}, {"Findings", "Notes"}, only_that, {}};
  c["subproject_other_name"] = {toy_with(sub_lib("", kStatic)), 0, {"[other-name] toy::toy", "has only toy. "}, {"Findings"}, also, {}};
  Files tested = toy_with(sub_lib("", kStatic + alias + "add_executable(toy_test test.cpp)\ntarget_link_libraries(toy_test PRIVATE toy)\n"));
  tested["test.cpp"] = "int main() {}\n";
  c["subproject_builds_tests"] = {tested, 0, {"[builds-extras] toy_test", "is built in every project"}, {"Findings"}, also, {}};
  tested["CMakeLists.txt"] = kHead + kStatic + alias + "if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)\n  add_executable(toy_test test.cpp)\nendif()\n" + kInstall + kInstallConfig;
  c["subproject_healthy_tests"] = {tested, 0, {kOther}, {"Findings", "Notes"}, also, {}};
  c["subproject_changes_settings"] = {
      toy_with(sub_lib("set(CMAKE_CXX_FLAGS \"${CMAKE_CXX_FLAGS} -DTOY_SET=1\" CACHE STRING \"\" FORCE)\nset(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib CACHE PATH \"\")\noption(BUILD_SHARED_LIBS \"\" OFF)\n", kStatic + alias)), 0,
      {"[changes-consumer] CMAKE_CXX_FLAGS", "-DTOY_SET=1", "[changes-consumer] CMAKE_ARCHIVE_OUTPUT_DIRECTORY", "before: not set"}, {"Findings", "BUILD_SHARED_LIBS"}, also, {}};
  c["subproject_forces_build_type"] = {
      toy_with(sub_lib("set(CMAKE_BUILD_TYPE Debug CACHE STRING \"\" FORCE)\n", kStatic + alias)), 0, {"after: Debug"}, {"Findings"}, only_that, {}};
  c["subproject_common_name"] = {toy_with(sub_lib("", kStatic + alias + "add_custom_target(uninstall)\n")), 0, {"[common-target-name] uninstall"}, {"Findings"}, also, {}};
  Files no_install = toy_with({{"CMakeLists.txt", kHead + "add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE include)\n"}, {"toyConfig.cmake", ""}});
  c["subproject_only"] = {no_install, 0, {kOther, "built a consumer for toy", "Nothing found in 1 target."}, {"installed build"}, only_that, {}};
  c["subproject_top_level_target"] = {
      toy_with(sub_lib("", kStatic + "if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)\n  " + alias + "endif()\n")), 1,
      {"[subproject-target] toy::toy", "is not there"}, {}, also, {}};
  Files example = toy_with(sub_lib("", kStatic + alias + "add_executable(show ${CMAKE_CURRENT_SOURCE_DIR}/show.cpp)\ntarget_include_directories(show PRIVATE ${CMAKE_SOURCE_DIR}/more)\n"));
  example["show.cpp"] = "#include <more.h>\nint main() {}\n";
  example["more/more.h"] = "\n";
  c["subproject_program_breaks"] = {example, 1, {"[subproject-build]", "built a consumer for toy::toy", "uses CMAKE_SOURCE_DIR"}, {}, also, {}};
  c["subproject_standard"] = {
      toy_with({{"CMakeLists.txt", kHead + "set(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\n" + kStatic + alias}, {"include/toy/toy.h", "#pragma once\n#include <version>\n#ifndef __cpp_lib_span\n#error C++20 is needed\n#endif\nint toy();\n"}}), 0,
      {"[needs-author-flags] #include <toy/toy.h>", "cxx_std_20"}, {"Findings"}, only_that, {}};
  c["subproject_macro"] = {
      toy_with({{"CMakeLists.txt", kHead + "add_definitions(-DTOY_SIZE=4)\n" + kStatic + alias}, {"include/toy/toy.h", "#pragma once\nstruct Toy { char c[TOY_SIZE]; };\nint toy();\n"}}), 1,
      {"[subproject-header] #include <toy/toy.h>", "TOY_SIZE"}, {"[needs-author-flags]"}, only_that, {}};
  c["subproject_does_not_configure"] = {toy_with({{"CMakeLists.txt", kHead + "message(FATAL_ERROR \"no\")\n"}}), 2, {"No result: the library does not configure"}, {}, only_that, {}};
  c["subproject_does_not_build"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + alias}, {"toy.cpp", "int toy( {\n"}}), 2, {"No result", "own build does not make them either"}, {"Findings"}, only_that, {}};
  c["subproject_no_library"] = {toy_with({{"CMakeLists.txt", kHead + "add_executable(app toy.cpp)\n"}, {"toy.cpp", "int main() {}\n"}}), 2, {"defines no library"}, {}, only_that, {}};
  c["subproject_writes"] = {
      toy_with(sub_lib("file(WRITE ${CMAKE_SOURCE_DIR}/toy_version.h \"#define V 1\\n\")\n", kStatic + alias)), 0, {"[writes-to-consumer] toy_version.h"}, {"Findings"}, also, {}};
  c["subproject_c_library"] = {
      Files{{"CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(toy LANGUAGES C)\nadd_library(toy STATIC toy.c)\ntarget_include_directories(toy PUBLIC include)\n" + alias},
            {"toy.c", "#include <toy.h>\nint toy(int new) { return new; }\n"}, {"include/toy.h", "int toy(int new);\n"}, {"toy.cpp", "\n"}},
      0, {"Nothing found in 1 target."}, {"Notes", "Not checked"}, only_that, {}};
  // A header that fails in both builds is no difference.
  c["subproject_header_not_alone"] = {toy_with({{"CMakeLists.txt", kHead + kStatic + alias}, {"include/toy/inside.h", "#error only from toy.h\n"}}), 0, {"Nothing found"}, {"Findings", "Notes"}, only_that, {}};
  Files bundled = toy_with({{"CMakeLists.txt", kHead + "add_subdirectory(third_party/other)\n" + kStatic + "target_link_libraries(toy PUBLIC other)\n" + alias},
                            {"third_party/other/CMakeLists.txt", "project(other LANGUAGES CXX)\nadd_library(other INTERFACE)\ntarget_include_directories(other INTERFACE .)\n"},
                            {"third_party/other/other.h", "\n"}, {"include/toy/part.h", "#include <other.h>\nstruct Part {};\n"}, {"include/toy/toy.h", "#pragma once\n#include \"part.h\"\nint toy();\n"}});
  c["subproject_bundled"] = {bundled, 0, {"built a consumer for toy::toy", "Nothing found in 1 target."}, {"Findings", "Notes", "for other"}, only_that, {}};
  c["subproject_shared_and_static"] = {toy_with(sub_lib("set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\n", replace_all(kStatic, " STATIC", "") + alias)), 0, {"== static build ==", "== shared build ==", kOther}, {"Findings"}, {as_part, "--shared-and-static"}, {}};
  c["subproject_with_prefix_option"] = {toy(), 2, {"--package"}, {}, {"--subproject-only", "--package", "toy"}, {}};

  // The previous version next to the source, and what its consumers lose.
  {
  const std::string kSince = "== compared with the previous version ==";
  const std::vector<std::string> since{"--previous", "@SOURCE@/../before", "--previous-only"}, since_too{"--previous", "@SOURCE@/../before"};
  auto compared = [&](Files now, const Files& before) {
    for (const auto& [name, text] : before) now["../before/" + name] = text;
    return now;
  };
  // rule is the COMPATIBILITY of the version file, body the CMakeLists.txt between project() and the package.
  auto release = [&](const std::string& version, const std::string& rule, const Files& changes = {}, const std::string& body = "", const std::string& after = "") {
    Files f = toy_with(changes);
    f["CMakeLists.txt"] = "cmake_minimum_required(VERSION 3.20)\nproject(toy VERSION " + version + " LANGUAGES CXX)\n" + (body.empty() ? kStatic : body) + kInstall + kInstallConfig +
                          "include(CMakePackageConfigHelpers)\nwrite_basic_package_version_file(${CMAKE_BINARY_DIR}/toyConfigVersion.cmake COMPATIBILITY " + rule + ")\n"
                          "install(FILES ${CMAKE_BINARY_DIR}/toyConfigVersion.cmake DESTINATION lib/cmake/toy)\n" + after;
    return f;
  };
  const std::string major = "SameMajorVersion";
  const Files first = release("1.2.0", major);
  const std::string kCore = replace_all(replace_all(replace_all(kStatic, "add_library(toy", "add_library(core"), "include_directories(toy", "include_directories(core"), "TARGETS toy", "TARGETS core");
  const std::string shim = kConfig + "add_library(toy::toy INTERFACE IMPORTED)\nset_target_properties(toy::toy PROPERTIES INTERFACE_LINK_LIBRARIES toy::core)\n";

  c["previous_healthy"] = {compared(release("1.3.0", major, {{"include/toy/more.h", "#pragma once\n"}}), first), 0,
                           {kSince, "toy: 1.2.0 before, 1.3.0 now", "built a consumer for toy::toy", "Still there: 1 target of the previous version."}, {"Findings", "Notes", "Not checked"}, since, {}};
  c["previous_and_installed"] = {compared(release("1.3.0", major, {{"include/toy/toy.h", "#pragma once\nint toy();\n"}, {"include/toy/part.h", ""}}), first), 1,
                                 {"== installed build ==", "Nothing found in 1 target.", kSince, "[lost-header] #include <toy/part.h>"}, {}, since_too, {}};
  c["previous_target_renamed"] = {compared(release("1.3.0", major, {}, kCore), first), 1,
                                  {"[lost-target] toy::toy", "toy::core", "NO consumer builds for toy::toy"}, {}, since, {}};
  c["previous_target_kept"] = {compared(release("1.3.0", major, {{"toyConfig.cmake", shim}}, kCore), first), 0, {"built a consumer for toy::toy"}, {"Findings", "Notes"}, since, {}};
  c["previous_header_moved"] = {compared(release("1.3.0", major, {{"include/toy/part.h", ""}, {"include/toy/inner/part.h", "#pragma once\nstruct Part {};\n"}, {"include/toy/toy.h", "#pragma once\n#include \"inner/part.h\"\nint toy();\n"}}), first), 1,
                                {"[lost-header] #include <toy/part.h>", "<prefix>/include/toy/inner/part.h"}, {}, since, {}};
  c["previous_private_header"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"include/toy/detail/x.h", "#pragma once\n"}})), 0, {"Still there"}, {"Findings", "Notes"}, since, {}};
  c["previous_header_not_alone"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"include/toy/x.h", "#ifndef TOY\n#error only from toy.h\n#endif\n"}})), 0, {"Notes", "[lost-header] #include <toy/x.h>"}, {"Findings"}, since, {}};
  c["previous_header_breaks"] = {compared(release("1.3.0", major, {{"include/toy/part.h", "#pragma once\nstruct Part { TOY_SIZE x; };\n"}, {"toy.cpp", "#define TOY_SIZE int\n#include <toy/toy.h>\nint toy() { return 1; }\n"}}), first), 1,
                                 {"[header-breaks] #include <toy/part.h>", "> <prefix>/include/toy/part.h", "and 1 more"}, {"[lost-header]"}, since, {}};
  c["previous_header_broken_before"] = {compared(release("1.3.0", major, {{"include/toy/x.h", "nonsense\n"}}), release("1.2.0", major, {{"include/toy/x.h", "more nonsense\n"}})), 0, {}, {"Findings", "Notes"}, since, {}};
  c["previous_target_breaks"] = {compared(release("1.3.0", major, {}, kStatic + "target_link_libraries(toy INTERFACE rsconsumer_no_such_library)\n"), first), 1,
                                 {"[target-breaks] toy::toy", "NO consumer builds for toy::toy"}, {"[lost-target]"}, since, {}};
  c["previous_version_refused"] = {compared(release("1.3.0", "ExactVersion"), first), 1, {"[lost-version] find_package(toy 1.2.0)", "1.3.0"}, {}, since, {}};
  c["previous_version_always_refused"] = {compared(release("1.3.0", "SameMinorVersion"), release("1.2.0", "SameMinorVersion")), 0, {"Notes", "[lost-version] find_package(toy 1.2.0)"}, {"Findings"}, since, {}};
  c["previous_version_file_gone"] = {compared(toy(), first), 1, {"[lost-version] find_package(toy 1.2.0)", "no version file"}, {}, since, {}};
  c["previous_version_lower"] = {compared(release("1.1.0", major), first), 1, {"[lost-version]", "lower"}, {}, since, {}};
  c["previous_new_major"] = {compared(release("2.0.0", major, {}, kCore), first), 0, {"[new-major-version] toy", "[lost-target] toy::toy"}, {"Findings", "[lost-version]", "[accepts-old-version]"}, since, {}};
  c["previous_new_major_nothing_lost"] = {compared(release("2.0.0", major), first), 0, {"Still there"}, {"Findings", "Notes"}, since, {}};
  c["previous_new_major_accepts"] = {compared(release("2.0.0", "AnyNewerVersion", {}, kCore), first), 0, {"[accepts-old-version] find_package(toy 1.2.0)", "[lost-target] toy::toy"}, {"Findings"}, since, {}};
  c["previous_zero_version"] = {compared(release("0.4.0", major, {}, kCore), release("0.3.0", major)), 0, {"[new-major-version]", "[lost-target]"}, {"Findings"}, since, {}};
  Files other_name = release("1.3.0", major);
  other_name["CMakeLists.txt"] = replace_all(other_name["CMakeLists.txt"], "toyConfig.cmake DESTINATION", "toyConfig.cmake RENAME toylibConfig.cmake DESTINATION");
  c["previous_package_renamed"] = {compared(other_name, first), 1, {"[lost-package] find_package(toy)", "toylib"}, {}, since, {}};
  c["previous_package_breaks"] = {compared(release("1.3.0", major, {{"toyConfig.cmake", "message(FATAL_ERROR \"set TOY_KIND\")\n"}}), first), 1, {"[package-breaks] find_package(toy)", "set TOY_KIND"}, {}, since, {}};
  auto parts = [&](const std::string& names) {
    return Files{{"toyConfig.cmake", "foreach(c IN LISTS toy_FIND_COMPONENTS)\n  if(NOT c MATCHES \"^(" + names + ")$\")\n    set(toy_FOUND 0)\n    set(toy_NOT_FOUND_MESSAGE \"no component ${c}\")\n    return()\n  endif()\nendforeach()\n"
                  "set(toy_known " + replace_all(names, "|", " ") + ")\n" + kConfig}};
  };
  c["previous_component"] = {compared(release("1.3.0", major, parts("core")), release("1.2.0", major, parts("core|net"))), 1, {"[lost-component] find_package(toy COMPONENTS net)", "no component net"}, {"COMPONENTS core)"}, since, {}};
  c["previous_component_kept"] = {compared(release("1.3.0", major, parts("core|net|more")), release("1.2.0", major, parts("core|net"))), 0, {}, {"Findings", "Notes"}, since, {}};
  c["previous_components_not_read"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"toyConfig.cmake", "set(toy_known ${toy_FIND_COMPONENTS})\n" + kConfig}})), 0, {}, {"Findings", "lost-component"}, since, {}};
  Files net = release("1.2.0", major, {{"toyConfig.cmake", kConfig + "if(net IN_LIST toy_FIND_COMPONENTS)\n  add_library(toy::net INTERFACE IMPORTED)\nendif()\nforeach(c IN LISTS toy_FIND_COMPONENTS)\n  if(NOT c STREQUAL \"net\")\n    set(toy_FOUND 0)\n  endif()\nendforeach()\n"}}), no_net = net;
  no_net["toyConfig.cmake"] = replace_all(no_net["toyConfig.cmake"], "add_library(toy::net ", "add_library(toy::web ");
  no_net["CMakeLists.txt"] = replace_all(no_net["CMakeLists.txt"], "1.2.0", "1.3.0");
  c["previous_target_of_a_component"] = {compared(no_net, net), 1, {"[lost-target] toy::net", "with the component net"}, {"toy::toy\n      was"}, since, {}};
  c["previous_variable"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"toyConfig.cmake", kConfig + "set(TOY_LIBRARIES toy::toy)\nset(TOY_EXTRA 1)\n"}})), 1, {"[lost-variable] TOY_LIBRARIES", "[lost-variable] TOY_EXTRA"}, {}, since, {}};
  const std::string function = "function(toy_generate)\nendfunction()\nfunction(_toy_inner)\nendfunction()\n";
  c["previous_function"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"toyConfig.cmake", kConfig + function}})), 1, {"[lost-function] toy_generate()"}, {"_toy_inner"}, since, {}};
  c["previous_dependency"] = {compared(release("1.3.0", major, {{"toyConfig.cmake", "include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\n" + kConfig}}), first), 0, {"[new-dependency] Threads"}, {"Findings"}, since, {}};
  c["previous_standard"] = {compared(release("1.3.0", major, {}, kStatic + "target_compile_features(toy PUBLIC cxx_std_20)\n"), release("1.2.0", major, {}, kStatic + "target_compile_features(toy PUBLIC cxx_std_17)\n")), 0, {"[newer-standard] toy::toy", "C++20"}, {"Findings"}, since, {}};
  c["previous_private_target"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"part.cpp", "int part() { return 1; }\n"}}, kStatic + "add_library(part STATIC part.cpp)\ntarget_link_libraries(toy PRIVATE part)\ninstall(TARGETS part EXPORT toyTargets)\n")), 0,
                                  {"Notes", "[lost-target] toy::part"}, {"Findings"}, since, {}};
  const std::string pc = "file(WRITE ${CMAKE_BINARY_DIR}/toy.pc \"Name: toy\\nDescription: toy\\nVersion: 1\\n\")\ninstall(FILES ${CMAKE_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)\n";
  c["previous_pc_file"] = {compared(release("1.3.0", major), release("1.2.0", major, {}, "", pc)), 1, {"[lost-pc-file] toy.pc"}, {}, since, {}};
  // The last package did not work before. The new major version counts for the file.
  Files two_packages = release("1.2.0", major, {{"zoo-config.cmake", "message(FATAL_ERROR no)\n"}}, "", pc + "install(FILES zoo-config.cmake DESTINATION lib/cmake/zoo)\n");
  c["previous_pc_file_new_major"] = {compared(release("2.0.0", major), two_packages), 0, {"[lost-pc-file] toy.pc", "[previous-version] find_package(zoo)"}, {"Findings"}, since, {}};
  c["previous_does_not_build"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"toy.cpp", "int toy( {\n"}})), 2, {"No result: the previous version: the library does not build"}, {}, since, {}};
  c["previous_did_not_work"] = {compared(release("1.3.0", major), release("1.2.0", major, {{"toyConfig.cmake", "message(FATAL_ERROR \"no\")\n"}})), 2, {"[previous-version] find_package(toy)"}, {"Findings"}, since, {}};
  c["previous_not_a_folder"] = {toy(), 2, {"is not a folder"}, {}, since, {}};
  c["previous_nothing_there"] = {toy_with({{"../before/readme.txt", "\n"}}), 2, {"neither a CMakeLists.txt nor an installed CMake package"}, {}, since, {}};
  c["previous_only_alone"] = {toy(), 2, {"--previous-only needs --previous"}, {}, {"--previous-only"}, {}};
  c["previous_and_subproject"] = {compared(release("1.3.0", major, {}, kStatic + alias), first), 0, {"== installed build ==", kOther, kSince}, {"Findings"}, {"--previous", "@SOURCE@/../before", "--subproject"}, {}};
  c["previous_relative_dependency"] = {
      compared(release("1.3.0", major, {{"deps/lib/cmake/ext/extConfig.cmake", "set(ext_OK 1)\n"}}, "find_package(ext REQUIRED)\n" + kStatic), release("1.2.0", major, {}, "find_package(ext REQUIRED)\n" + kStatic)), 0,
      {"Still there"}, {"Findings"}, {"--previous", "@SOURCE@/../before", "--previous-only", "--", "-DCMAKE_PREFIX_PATH=deps"}, {}};
  auto by_variables = [&](const std::string& version, const Files& changes) {
    Files f = release(version, major, changes);
    f["toyConfig.cmake"] = "get_filename_component(p \"${CMAKE_CURRENT_LIST_DIR}/../../..\" ABSOLUTE)\nset(TOY_INCLUDE_DIRS \"${p}/include\")\nfile(GLOB TOY_LIBRARIES \"${p}/lib/*toy*.*\")\n";
    f["CMakeLists.txt"] = replace_all(replace_all(f["CMakeLists.txt"], " EXPORT toyTargets)", ")"), "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n", "");
    return f;
  };
  c["previous_variables"] = {compared(by_variables("1.3.0", {{"include/toy/part.h", ""}, {"include/toy/toy.h", "#pragma once\nint toy();\n"}}), by_variables("1.2.0", {})), 1,
                             {"built a consumer for TOY_LIBRARIES", "[lost-header] #include <toy/part.h>", "1 finding."}, {}, since, {}};
  c["previous_variables_gone"] = {compared(release("1.3.0", major), by_variables("1.2.0", {})), 1, {"[lost-variable] TOY_LIBRARIES", "[lost-variable] TOY_INCLUDE_DIRS"}, {"[lost-header]", "[target-breaks]"}, since, {}};
  c["previous_dependency_not_here"] = {compared(release("1.3.0", major, {{"toyConfig.cmake", "find_package(NoSuchThing REQUIRED)\n" + kConfig}}), first), 2, {"[dependency-not-here] find_package(toy)", "NoSuchThing"}, {"Findings"}, since, {}};
  // In a workflow both are below the same folder. What the old one says about its
  // files is not about the new ones.
  Files inside = release("1.3.0", major, {{"include/toy/part.h", ""}, {"include/toy/toy.h", "#pragma once\nint toy();\n"}});
  for (const auto& [name, text] : first) inside["previous/" + name] = text;
  inside["previous/README.md"] = "```cpp\n#include <toy/part.h>\n```\n";
  c["previous_inside_the_source"] = {inside, 1, {"Nothing found in 1 target.", "[lost-header] #include <toy/part.h>"}, {"[documented-header]", "Notes"}, {"--previous", "@SOURCE@/previous"}, {}};
  // A folder that only has the installed files, see run_case().
  c["previous_installed"] = {compared(release("1.3.0", major, {{"include/toy/part.h", ""}, {"include/toy/toy.h", "#pragma once\nint toy();\n"}}), first), 1, {}, {}, {}, {}};
  }

  // With pkg-config. toy.pc is made from toy.pc.in.
  {
  const std::vector<std::string> only{"--pkg-config-only"};
  const std::string install_pc = "include(GNUInstallDirs)\nconfigure_file(toy.pc.in toy.pc @ONLY)\ninstall(FILES ${CMAKE_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)\n";
  const std::string top = "prefix=@CMAKE_INSTALL_PREFIX@\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\nName: toy\nDescription: a toy\n";
  const std::string good = top + "Version: @PROJECT_VERSION@\nCflags: -I${includedir}\nLibs: -L${libdir} -ltoy\n";
  const std::string plain_install = "install(TARGETS toy EXPORT toyTargets LIBRARY DESTINATION lib ARCHIVE DESTINATION lib RUNTIME DESTINATION bin)\n";
  const std::string library = replace_all(kStatic, "install(TARGETS toy EXPORT toyTargets)\n", plain_install);
  auto with = [&](const std::string& text, const Files& changes = {}, const std::string& make = {}) {
    Files f = toy_with({{"CMakeLists.txt", kHead + (make.empty() ? library : make) + kInstall + kInstallConfig + install_pc}, {"toy.pc.in", text}});
    for (const auto& [name, t] : changes) f[name] = t;
    return f;
  };
  // Without a CMake package.
  auto bare = [&](Files f) {
    f["CMakeLists.txt"] = replace_all(replace_all(replace_all(f["CMakeLists.txt"], kInstallConfig, ""), "install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n", ""), " EXPORT toyTargets", "");
    return f;
  };
  const std::string shared = replace_all(library, " STATIC ", " SHARED ");

  c["pc_healthy"] = {with(good), 0, {"== installed build ==", "== used with pkg-config ==", "built a consumer for toy.pc", "Nothing found in 1 .pc file."}, {"Findings", "Notes", "Not checked"}, {"--pkg-config"}, {}};
  c["pc_healthy_alone"] = {bare(with(good)), 0, {"Nothing found in 1 .pc file."}, {"Findings", "Notes", "Not checked", "installed build"}, only, {}};
  c["pc_healthy_shared"] = {with(good, {}, shared), 0, {"Nothing found in 1 .pc file."}, {"Findings", "Notes", "Not checked"}, only, {}};
  c["pc_and_previous"] = {with(good, {{"../before/CMakeLists.txt", with(good)["CMakeLists.txt"]}, {"../before/toy.pc.in", good}, {"../before/toyConfig.cmake", kConfig}, {"../before/toy.cpp", toy()["toy.cpp"]},
                                      {"../before/include/toy/toy.h", toy()["include/toy/toy.h"]}, {"../before/include/toy/part.h", "#pragma once\n"}}), 0,
                          {"== used with pkg-config ==", "== compared with the previous version =="}, {"Findings"}, {"--pkg-config", "--previous", "@SOURCE@/../before"}, {}};
  c["pc_none"] = {toy(), 2, {"the library installs no .pc file"}, {"Findings"}, only, {}};
  Files forgotten = with(good);
  forgotten["CMakeLists.txt"] = replace_all(forgotten["CMakeLists.txt"], install_pc, "");
  c["pc_not_installed"] = {forgotten, 2, {"the library installs no .pc file. <source>/toy.pc.in was not installed"}, {}, only, {}};
  Files moved = with(good);
  moved["CMakeLists.txt"] = replace_all(moved["CMakeLists.txt"], "lib/pkgconfig", "lib/cmake/toy");
  c["pc_wrong_folder"] = {moved, 1, {"[pc-wrong-folder] toy.pc", "<prefix>/lib/cmake/toy/toy.pc"}, {}, only, {}};
  c["pc_double_path"] = {with("prefix=@CMAKE_INSTALL_PREFIX@\nlibdir=${prefix}/@CMAKE_INSTALL_FULL_LIBDIR@\nincludedir=${prefix}/@CMAKE_INSTALL_FULL_INCLUDEDIR@\nName: toy\nDescription: a toy\nVersion: 1.0\nCflags: -I${includedir}\nLibs: -L${libdir} -ltoy\n"), 1,
                         {"[pc-wrong-path] toy.pc", "> -I<prefix>", "The library is in <prefix>/lib.", "2 findings."}, {"Notes"}, only, {}};
  c["pc_not_filled_in"] = {with(top + "Version: @toy_VERSION_STRING@\nCflags: -I${includedir}\nLibs: -L${libdir} -ltoy @TOY_LIBS_@\n"), 1, {"[pc-version] toy.pc", "has no version"}, {}, only, {}};
  Files copied = with(good);
  copied["CMakeLists.txt"] = replace_all(copied["CMakeLists.txt"], "toy.pc @ONLY", "toy.pc COPYONLY");
  c["pc_copied"] = {copied, 1, {"[pc-not-filled-in] toy.pc", "has @PROJECT_VERSION@ that nothing has filled in in Version.", "in the variable prefix."}, {"[pc-wrong-path]"}, only, {}};
  c["pc_target_name"] = {with(good + "Requires: Threads::Threads\n"), 1, {"the name of a CMake target in Requires"}, {}, only, {}};
  c["pc_semicolons"] = {with(top + "Version: 1.0\nCflags: -I${includedir}\nLibs: -L${libdir} -ltoy;-lm\n"), 1, {"a CMake list with semicolons in Libs"}, {}, only, {}};
  c["pc_unused_variable"] = {with("odd=@CMAKE_INSTALL_PREFIX@;$<1:x>\n" + good), 0, {"Notes", "in the variable odd, which none of its fields needs"}, {"Findings"}, only, {}};
  c["pc_undefined_variable"] = {with(replace_all(good, "libdir=${prefix}/lib", "libdir=${exec_prefix}/lib")), 1, {"uses ${exec_prefix}, and no line before that sets it"}, {}, only, {}};
  c["pc_no_cflags"] = {with(replace_all(good, "Cflags: -I${includedir}\n", "")), 1, {"[pc-header] toy.pc", "gives no folder for headers", "none of the 2 headers"}, {}, only, {}};
  c["pc_inner_folder"] = {with(replace_all(good, "Cflags: -I${includedir}", "Cflags: -I${includedir}/toy"), {{"include/toy/toy.h", "#pragma once\n#include <toy/part.h>\nint toy();\n"}}), 1, {"[pc-header] #include <toy.h>", "With the CMake target toy::toy it does, with -I<prefix>/include. Cflags lacks that."}, {}, only, {}};
  c["pc_other_name"] = {with(good, {}, library + "set_target_properties(toy PROPERTIES OUTPUT_NAME toy-1)\n"), 1, {"[pc-library-not-found] -ltoy", "the installed file is <prefix>/lib/libtoy-1.a"}, {}, only, {}};
  c["pc_no_library_folder"] = {with(replace_all(good, "-L${libdir} ", "")), 1, {"[pc-library-not-found] -ltoy", "gives no -L for that folder"}, {}, only, {}};
  c["pc_no_libs"] = {with(replace_all(good, "Libs: -L${libdir} -ltoy\n", "")), 1, {"[pc-library-not-found] toy.pc", "does not name the installed library"}, {}, only, {}};
  const std::string part = "add_library(part STATIC part.cpp)\n" + library + "target_link_libraries(toy PRIVATE part)\n";
  const Files uses_part{{"part.cpp", "int part() { return 1; }\n"}, {"toy.cpp", "int part();\nint toy() { return part(); }\n"}};
  c["pc_library_not_installed"] = {bare(with(good + "Libs.private: -lpart\n", uses_part, part)), 1, {"[pc-library-not-found] -lpart", "Your build makes that library, and it was not installed"}, {}, only, {}};
  c["pc_undefined_symbols"] = {with(good, uses_part, part + "install(TARGETS part EXPORT toyTargets ARCHIVE DESTINATION lib)\n"), 1, {"[pc-undefined-symbols] toy.pc", "lacks part", "libpart.a would give that."}, {}, only, {}};
  c["pc_private_library"] = {with(good + "Libs.private: -lpart\n", uses_part, part + "install(TARGETS part EXPORT toyTargets ARCHIVE DESTINATION lib)\n"), 0, {"Notes", "[pc-needs-static] toy.pc"}, {"Findings"}, only, {}};
  c["pc_macro"] = {with(good, {{"include/toy/part.h", "#pragma once\n#ifndef TOY_STATIC\nint no = TOY_API;\n#endif\n"}}, library + "target_compile_definitions(toy PUBLIC TOY_STATIC)\n"), 1, {"[pc-header] #include <toy/part.h> and 1 more", "with -DTOY_STATIC. Cflags lacks that."}, {}, only, {}};
  c["pc_macro_alone"] = {bare(with(good, {{"include/toy/part.h", "#pragma once\n#ifndef TOY_STATIC\nint no = TOY_API;\n#endif\n"}}, library + "target_compile_definitions(toy PUBLIC TOY_STATIC)\n")), 1, {"In your own build it does, with -DTOY_STATIC"}, {}, only, {}};
  c["pc_header_not_alone"] = {with(good, {{"include/toy/part.h", "#pragma once\ninline Later later;\n"}, {"include/toy/toy.h", "#pragma once\nint toy();\n"}}), 0, {"Nothing found"}, {"Findings", "[pc-header]"}, only, {}};
  c["pc_requires_missing"] = {with(good + "Requires: rs_no_such_module\n"), 2, {"[dependency-not-here] pkg-config --cflags --libs toy", "rs_no_such_module", "No .pc file could be tried"}, {"Findings"}, only, {}};
  c["pc_requires_own"] = {with(good + "Requires: toy-part\n", {{"toy-part.pc.in", "Name: x\n"}}), 1, {"[pc-broken]", "asks for toy-part. <source>/toy-part.pc.in was not installed."}, {}, only, {}};
  c["pc_no_name"] = {with(replace_all(good, "Name: toy\n", "")), 1, {"[pc-broken]"}, {}, only, {}};
  c["pc_version"] = {with(replace_all(good, "@PROJECT_VERSION@", "0.9")), 0, {"[pc-version] toy.pc", "says version 0.9, and project() in the CMakeLists.txt says 1.0"}, {"Findings"}, only, {}};
  c["pc_version_with_letter"] = {with(replace_all(good, "@PROJECT_VERSION@", "v@PROJECT_VERSION@")), 1, {"[pc-version] toy.pc", "says version v1.0, and for pkg-config that is lower than 0"}, {}, only, {}};
  c["pc_fixed_prefix"] = {with(replace_all(good, "-L${libdir} -ltoy", "@CMAKE_INSTALL_PREFIX@/lib/libtoy.a")), 0, {"[pc-fixed-prefix] toy.pc"}, {"Findings"}, only, {}};
  c["pc_fixed_prefix_allowed"] = c["pc_fixed_prefix"];
  c["pc_fixed_prefix_allowed"].expect = {"Nothing found"};
  c["pc_fixed_prefix_allowed"].reject = {"Notes"};
  c["pc_fixed_prefix_allowed"].args.push_back("--allow-fixed-prefix");
  c["pc_header_only"] = {with(replace_all(good, "Libs: -L${libdir} -ltoy\n", ""), {}, "add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\ninstall(TARGETS toy EXPORT toyTargets)\n"), 0, {"Nothing found"}, {"Findings", "Notes", "Not checked"}, only, {}};
  Files two = with(good);
  two["CMakeLists.txt"] += "file(WRITE ${CMAKE_BINARY_DIR}/other.pc \"Name: other\\nDescription: other\\nVersion: 1\\nLibs: -lnothere_rs\\n\")\ninstall(FILES ${CMAKE_BINARY_DIR}/other.pc DESTINATION lib/pkgconfig)\n";
  c["pc_one_of_two"] = {two, 0, {"Nothing found in 1 .pc file."}, {"other"}, {"--pkg-config-only", "--package", "toy"}, {}};
  c["pc_two"] = {two, 0, {"built a consumer for toy.pc", "[dependency-not-here] -lnothere_rs"}, {"Findings"}, only, {}};
  c["pc_temp_folder_with_space"] = {with(good), 2, {"No result: files for pkg-config rarely work in a folder such as", "Set TMPDIR to another place"}, {"Findings"}, only, {}};
  c["pc_only_and_headers"] = {with(good), 2, {"--pkg-config-only leaves that out"}, {}, {"--pkg-config-only", "--headers"}, {}};
  c["pc_odd_option"] = {with(replace_all(good, "-I${includedir}", "-I${includedir} -o @CMAKE_SOURCE_DIR@/../../out.txt")), 2, {"[pc-odd-option] toy.pc", "gives consumers the option -o"}, {"Findings"}, only, [](const fs::path& s) { return !fs::exists(s / "../out.txt") && !fs::exists(s / "../../out.txt"); }};
  c["pc_c_library"] = {{{"CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(toy VERSION 1.0 LANGUAGES C)\nadd_library(toy STATIC toy.c)\ntarget_include_directories(toy PRIVATE include)\ninstall(TARGETS toy ARCHIVE DESTINATION lib)\ninstall(DIRECTORY include/ DESTINATION include)\n" + install_pc},
                         {"toy.pc.in", good}, {"toy.c", "#include <toy.h>\n#include <math.h>\ndouble toy(double x) { return cos(x) * pow(x, x); }\n"}, {"include/toy.h", "#pragma once\ndouble toy(double x);\n"}, {"toy.cpp", "\n"}}, 1,
                        {"[pc-undefined-symbols] toy.pc", "A C program that uses it lacks cos", "-lm would give that."}, {}, only, {}};
  c["pc_c_library_private"] = c["pc_c_library"];
  c["pc_c_library_private"].files["toy.pc.in"] += "Libs.private: -lm\n";
  c["pc_c_library_private"].exit_code = 0;
  c["pc_c_library_private"].expect = {"[pc-needs-static] toy.pc"};
  }
  return c;
}

int fail(const std::string& why, const std::string& output) {
  std::cerr << why << "\n--- output ---\n" << output;
  return 1;
}

}  // namespace

static int run_case(int argc, char** argv) {
  const fs::path self = fs::absolute(argv[0]);
  if (self.stem() != "cases") {  // a copy that programs_in_current_folder has made
    write_file(get_env("RSCONSUMER_TEST_MARK"), "was started\n");
    return 0;
  }
  if (argc != 3) return 2;
  const std::string tool = fs::absolute(argv[1]).string(), name = argv[2];
  auto all = cases();
  auto it = all.find(name);
  if (it == all.end()) return fail("no such case: " + name, "");
  const Case& c = it->second;

  fs::path dir = make_temp_folder(fs::canonical(fs::temp_directory_path()));
  if (std::string more = name == "prefix_with_space" || name == "pc_temp_folder_with_space" ? " with space" : name == "library_gone_from_components_folder" ? " components" : name == "odd_temp_folder" ? " [1]" : contains(name, "letters") ? kLetters : ""; !more.empty()) {
    fs::rename(dir, dir.string() + more);
    dir += more;
  }
  const fs::path src = dir / "toy", tmp = dir / (name == "file_read_first_outside" ? "tmp/a/b/c" : "tmp");
  fs::create_directories(tmp);
  for (const char* v : {"TMPDIR", "TMP", "TEMP"}) set_env(v, tmp.string());
  // A stray DESTDIR must not redirect the install.
  set_env("DESTDIR", (dir / "destdir").generic_string());
  if (name == "package_registry") set_env("HOME", (dir / "home").string());
  for (const auto& [file, text] : c.files) write_file((src / file).lexically_normal(), text);
  const auto writable = fs::status(src / "toy.cpp").permissions();
  if (name == "healthy") fs::permissions(src / "toy.cpp", fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read);

  std::vector<std::string> args{tool, "check", src.string()};
  const fs::path outside = dir / "precious/file.txt";
  if (fs::exists(outside)) fs::permissions(outside, fs::perms::owner_read);
  // Installs the library in p, without rsconsumer.
  auto install = [&](const fs::path& p, const std::string& type) {
    set_env("DESTDIR", "");
    const std::string b = (dir / ("b" + type)).string();
    RunResult r = run({"cmake", "-S", src.string(), "-B", b, "-DCMAKE_INSTALL_PREFIX=" + p.string(), "-DCMAKE_BUILD_TYPE=" + type}, dir, 100);
    if (r.ok()) r = run({"cmake", "--build", b, "--config", type}, dir, 100);
    if (r.ok()) r = run({"cmake", "--install", b, "--config", type}, dir, 100);
    return r;
  };
  if (name == "prefix_two_builds") {
    const fs::path p = dir / "installed";
    for (const char* type : {"Debug", "Release"})
      if (auto r = install(p, type); !r.ok()) return fail("the toy library does not install", r.output);
    for (const char* type : {"Debug", "Release"}) {
      RunResult r = run({tool, "check", "--prefix", p.string(), "--", std::string("-DCMAKE_BUILD_TYPE=") + type}, dir, 200);
      if (r.code != 0 || !contains(r.output, "Nothing found in 1 target.") || contains(r.output, "not checked")) return fail(std::string("healthy prefix, ") + type, r.output);
    }
    for (const auto& f : list_files(p / "lib"))
      if (f.stem().string().ends_with("toyd")) fs::remove(f);
    RunResult r = run({tool, "check", "--prefix", p.string()}, dir, 200);
    if (r.code != 1 || !contains(r.output, "[package-broken] find_package(toy)")) return fail("the Debug library is gone", r.output);
  } else if (name == "prefix_two_versions") {
    const fs::path p = fs::canonical(dir) / "installed";
    for (const char* version : {"1.0", "2.0"}) {
      set_env("TOY_VERSION", version);
      if (auto r = install(p, "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    }
    RunResult r = run({tool, "check", "--prefix", p.string()}, dir, 200);
    if (r.code != 0 || !contains(r.output, "Nothing found in 1 target. 1 thing not checked.") || !contains(r.output, "[config-file] <prefix>/lib/cmake/toy-"))
      return fail("two versions", r.output);
    for (const std::string version : {"1.0", "2.0"}) {
      fs::remove(p / ("lib/cmake/toy-" + version) / "toyTargets.cmake");
      r = run({tool, "check", "--prefix", p.string(), "--", "-Dtoy_DIR=" + (p / ("lib/cmake/toy-" + version)).generic_string()}, dir, 200);
      if (r.code != 1 || !contains(r.output, "[package-broken] find_package(toy)")) return fail("broken version " + version, r.output);
    }
  } else if (name == "previous_installed") {
    // The old one was installed long ago, the new one may be installed too.
    const fs::path before = dir / "installed before", now = dir / "installed now";
    auto from = [&](const fs::path& source, const fs::path& p, const std::string& b) {
      set_env("DESTDIR", "");
      RunResult r = run({"cmake", "-S", source.string(), "-B", (dir / b).string(), "-DCMAKE_INSTALL_PREFIX=" + p.string(), "-DCMAKE_BUILD_TYPE=Release"}, dir, 100);
      if (r.ok()) r = run({"cmake", "--build", (dir / b).string(), "--config", "Release"}, dir, 100);
      if (r.ok()) r = run({"cmake", "--install", (dir / b).string(), "--config", "Release"}, dir, 100);
      return r;
    };
    if (auto r = from(dir / "before", before, "b1"); !r.ok()) return fail("the previous version does not install", r.output);
    if (auto r = from(src, now, "b2"); !r.ok()) return fail("the toy library does not install", r.output);
    const size_t files = list_files(before).size() + list_files(now).size();
    for (const auto& what : {std::vector<std::string>{"--prefix", now.string()}, {src.string()}}) {
      args = {tool, "check", "--previous", before.string(), "--previous-only"};
      args.insert(args.end(), what.begin(), what.end());
      RunResult r = run(args, dir, 200);
      if (r.code != 1 || !contains(r.output, "[lost-header] #include <toy/part.h>") || !contains(r.output, "1 finding.")) return fail("compared with an installed one", r.output);
    }
    if (list_files(before).size() + list_files(now).size() != files) return fail("an installed folder changed", "");
  } else if (name == "prefix_other_copy_named") {
    // The options or the environment name another copy of a package in the prefix.
    const std::string other = (src / "ext").generic_string();
    set_env("ext_DIR", other);
    if (auto r = install(dir / "installed", "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    set_env("ext_DIR", "");
    for (const bool by_option : {true, false}) {
      set_env("ext_ROOT", by_option ? "" : other);
      RunResult r = run({tool, "check", "--prefix", (dir / "installed").string(), "--", "-D" + std::string(by_option ? "ext" : "none") + "_DIR=" + other}, dir, 200);
      if (r.code != 0 || !contains(r.output, "built a consumer for ext::ext (package ext)")) return fail(by_option ? "ext_DIR" : "ext_ROOT", r.output);
    }
  } else if (name == "prefix_relative") {
    // Relative to the folder where rsconsumer is started.
    fs::rename(src / "deps", dir / "deps");
    write_file(src / "chain.cmake", "\n");
    set_env("CMAKE_PREFIX_PATH", (dir / "deps").generic_string());
    if (auto r = install(dir / "installed", "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    set_env("CMAKE_PREFIX_PATH", "");
    RunResult r = run({tool, "check", "--prefix", "installed", "--", "-DCMAKE_PREFIX_PATH=deps", "-DCMAKE_TOOLCHAIN_FILE=toy/chain.cmake"}, dir, 200);
    if (r.code != 0 || !contains(r.output, "Nothing found in 1 target.") || contains(r.output, "not checked")) return fail("relative paths", r.output);
  } else if (name == "prefix_one_of_two_packages") {
    const std::string p = (dir / "installed").string();
    if (auto r = install(p, "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    RunResult r = run({tool, "check", "--prefix", p, "--package", "toy", "--headers"}, dir, 200);
    if (r.code != 0 || !contains(r.output, "Nothing found in 1 target.") || !contains(r.output, "may belong to another package")) return fail("a header of the other package", r.output);
    r = run({tool, "check", "--prefix", p, "--package", "net", "--headers"}, dir, 200);
    if (r.code != 1 || !contains(r.output, "[header-not-standalone] #include <net/list.h>") || contains(r.output, "toy::toy (package")) return fail("a header of the package", r.output);
  } else if (name == "prefix_pc_files") {
    // Headers, folders and libraries whose names say nothing about the .pc file.
    const fs::path p = fs::canonical(dir) / "installed", pc = p / "lib/pkgconfig/toy.pc";
    if (auto r = install(p, "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    fs::rename(p / "include/toy", p / "include/play");
    fs::rename(p / "include/play/toy.h", p / "include/play/play.h");
    const std::string head = "prefix=" + p.generic_string() + "\nName: toy\nDescription: a toy\nVersion: 1.0\n", cflags = "Cflags: -I${prefix}/include\n", libs = "Libs: -L${prefix}/lib -ltoy\n";
    const std::string no_header = "[headers] toy.pc", no_library = "[pc-library-not-found] toy.pc", no_folder = "[pc-wrong-path] toy.pc", other_name = "[pc-library-not-found] -lplay";
    struct Try { std::string text; int code; std::vector<std::string> expect, reject; };
    for (const Try& t : {Try{head + cflags + libs, 0, {no_header, "1 thing not checked"}, {no_library, no_folder}},
                         Try{head + "Cflags: -I${prefix}/include/none\n" + libs, 0, {no_header, no_folder, "Notes"}, {no_library}},
                         Try{head + cflags, 0, {no_library, "lack -ltoy"}, {"Findings"}},
                         Try{head + cflags + "Libs: -L${prefix}/lib -lplay\n", 1, {other_name, "libtoy.a"}, {}}}) {
      write_file(pc, t.text);
      const RunResult r = run({tool, "check", "--prefix", p.string(), "--pkg-config-only"}, dir, 200);
      bool good = r.code == t.code;
      for (const auto& e : t.expect) good = good && contains(r.output, e);
      for (const auto& e : t.reject) good = good && !contains(r.output, e);
      if (!good) return fail("with this file:\n" + t.text, r.output);
    }
  } else if (name == "prefix_inner_folder") {
    const fs::path p = fs::canonical(dir) / "installed";
    if (auto r = install(p, "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    RunResult r = run({tool, "check", "--prefix", (p / "lib").string()}, dir, 200);
    if (r.code != 2 || !contains(r.output, "Use --prefix " + real_path(p).generic_string())) return fail("the lib folder of a prefix", r.output);
  } else if (name == "prefix_by_link") {
    fs::create_directory(dir / "toy-1.0");
    fs::create_directory_symlink("toy-1.0", dir / "toy-link");
    if (auto r = install(dir / "toy-link", "Release"); !r.ok()) return fail("the toy library does not install", r.output);
    fs::rename(dir / "toy-1.0/lib", dir / "toy-1.0/lib64");
    fs::create_directory_symlink("lib64", dir / "toy-1.0/lib");
    RunResult r = run({tool, "check", "--prefix", (dir / "toy-link").string()}, dir, 200);
    if (r.code != 0 || !contains(r.output, "followed the #include lines of 2") || !contains(r.output, "Nothing found in 1 target.") || contains(r.output, "not checked") || contains(r.output, "Notes"))
      return fail("healthy prefix behind a link", r.output);
  } else if (name == "prefix_mode") {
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
    // Nobody can tell where the headers of such a target are.
    for (const auto& f : list_files(p))
      if (f.filename() == "toyTargets.cmake") {
        const std::string text = read_file(f);
        write_file(f, replace_all(text, "INTERFACE_INCLUDE_DIRECTORIES", "INTERFACE_TOY_DIRECTORIES"));
        r = run(args, dir, 200);
        write_file(f, text);
        if (r.code != 0 || !contains(r.output, "[headers] installed headers")) return fail("prefix without an include folder", r.output);
      }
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
    if (name == "closed_output") args = {"sh", "-c", "\"$0\" check \"$1\" --json \"$2\" <&- >&- 2>&-", tool, src.string(), (dir / "out.json").string()};
    fs::path from = dir;
    if (name == "programs_in_current_folder") {
      from = src;
      set_env("RSCONSUMER_TEST_MARK", (src / "planted.txt").string());
      for (const char* program : {"cmake", "cl", "gcc", "g++", "c++", "ninja"})
        fs::copy_file(fs::path(self), src / (std::string(program) + fs::path(self).extension().string()));
      // Windows also looks for DLLs in the current folder.
      for (const char* dll : {"vcruntime140.dll", "msvcp140.dll", "libstdc++-6.dll", "libgcc_s_seh-1.dll"}) {
        write_file(src / dll, "no library\n");
        std::string all = read_file(tool);
        std::transform(all.begin(), all.end(), all.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (contains(all, std::string(dll) + std::string(1, '\0'))) return fail(std::string("needs ") + dll, "");
      }
      // A path with a space must not make Windows start "a.exe".
      fs::copy_file(self, dir / ("a" + self.extension().string()));
      const fs::path moved = dir / "a folder" / fs::path(tool).filename();
      fs::create_directories(moved.parent_path());
      fs::copy_file(tool, moved);
      args[0] = moved.string();
    }
    if (name == "source_with_a_pipe") {
      fs::create_directories(src / ".git/locked");
      if (auto r = run({"mkfifo", (src / ".git/pipe").string()}, dir, 10); !r.ok()) return fail("mkfifo", r.output);
      fs::create_symlink("nothing", src / ".git/dangling");
      write_file(src / ".git/locked/file.txt", "text\n");
      fs::permissions(src / ".git/locked", fs::perms::owner_read | fs::perms::owner_exec);
    }
    RunResult r = run(args, from, 280);
    if (name == "source_with_a_pipe") fs::permissions(src / ".git/locked", fs::perms::owner_all);
    if (r.code != c.exit_code) return fail("exit code " + std::to_string(r.code) + ", expected " + std::to_string(c.exit_code), r.output);
    for (const auto& s : c.expect)
      if (!contains(r.output, s)) return fail("not in the output: " + s, r.output);
    for (const auto& s : c.reject)
      if (contains(r.output, s)) return fail("should not be in the output: " + s, r.output);
    if (contains(r.output, "passed")) return fail("the word passed is never used", r.output);
    if (c.after && !c.after(src)) return fail("extra check", r.output);
  }
  if (name == "keep") {
    if (fs::is_empty(tmp)) return fail("the temporary folder is gone", "");
    fs::remove_all(tmp);
    fs::create_directory(tmp);
  }
  if (!fs::is_empty(tmp)) return fail("temporary files were left behind", "");
  if (fs::exists(dir / "destdir")) return fail("DESTDIR was used", "");
  fs::permissions(src / "toy.cpp", writable);
  if (fs::exists(outside)) fs::permissions(outside, fs::perms::owner_all);
  fs::remove_all(dir);
  return 0;
}

int main(int argc, char** argv) {
  try {
    return run_case(argc, argv);
  } catch (const std::exception& e) {
    return fail(e.what(), "");
  }
}
