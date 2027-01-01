// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <iostream>
#include <sstream>

#include "check.h"
#include "cmake_files.h"
#include "commands.h"
#include "includes.h"
#include "pkgconfig.h"
#include "run.h"

static int failures = 0;

#define CHECK(x)                                                        \
  do {                                                                  \
    if (!(x)) {                                                         \
      std::cerr << "line " << __LINE__ << ": " << #x << " is false\n"; \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

static void long_output() {
  std::string out;
  const std::string part(1 << 20, 'x');
  add_output(out, "first", 5);
  for (int i = 0; i < 200; ++i) add_output(out, part.data(), part.size());
  add_output(out, "last", 4);
  CHECK(out.size() < (70u << 20));
  CHECK(out.starts_with("first"));
  CHECK(out.ends_with("last"));
  CHECK(contains(out, "\n[...]\n"));
}

// CMake would never run this, but the reader sees it.
static void doubled_variable() {
  const fs::path build = make_temp_folder(fs::temp_directory_path());
  std::string text = "set(a 0123456789)\n";
  for (int i = 0; i < 100; ++i) text += "set(a \"${a}${a}\")\n";
  write_file(build / "cmake_install.cmake", text + "file(INSTALL DESTINATION \"${CMAKE_INSTALL_PREFIX}/lib\" TYPE FILE FILES x)\n");
  CHECK(outside_destinations(build, "/prefix").empty());
  write_file(build / "cmake_install.cmake", text + "file(INSTALL DESTINATION \"${CMAKE_INSTALL_PREFIX}/${a}\" TYPE FILE FILES x)\n");
  CHECK(outside_destinations(build, "/prefix").size() == 1);
  remove_folder(build);
}

// A link with a full path into the source must not lead back to it from the copy.
static void copied_links() {
#ifndef _WIN32
  const fs::path dir = real_path(make_temp_folder(fs::temp_directory_path())), from = dir / "from", to = dir / "to";
  write_file(from / "a/f.txt", "x");
  fs::create_directory_symlink(from / "a", from / "full");
  fs::create_symlink(from / "a/f.txt", from / "file");
  fs::create_symlink(from / "not_there_yet", from / "new");
  fs::create_directory_symlink("a", from / "short");
  fs::create_directory_symlink(dir, from / "outside");
  copy_folder(from, to);
  CHECK(fs::read_symlink(to / "full") == to / "a");
  CHECK(fs::read_symlink(to / "file") == to / "a/f.txt");
  CHECK(fs::read_symlink(to / "new") == to / "not_there_yet");
  CHECK(fs::read_symlink(to / "short") == "a");
  CHECK(fs::read_symlink(to / "outside") == dir);
  remove_folder(dir);
#endif
}

// Only entries for folders that are ours may go.
static void windows_registry() {
#ifdef _WIN32
  const std::string key = "HKCU\\Software\\Kitware\\CMake\\Packages\\rsconsumer_unit";
  const fs::path here = fs::temp_directory_path();
  const auto had = package_registry_keys();
  auto add = [&](const std::string& name, const std::string& folder) { return run({"reg", "add", key, "/v", name, "/d", folder, "/f"}, here, 60).ok(); };
  auto there = [&](const std::string& name) { return run({"reg", "query", key, "/v", name}, here, 60).ok(); };
  CHECK(add("other", "C:/other/build"));
  CHECK(add("ours", "C:/temp/rsconsumer-1/author/build"));
  CHECK(add("near", "C:/temp/rsconsumer-12/author/build"));
  forget_packages("c:/Temp/rsconsumer-1", had);
  CHECK(!there("ours"));
  CHECK(there("other"));
  CHECK(there("near"));
  forget_packages("C:/other", had);
  forget_packages("C:/temp/rsconsumer-12", had);
  CHECK(!run({"reg", "query", key}, here, 60).ok());
  CHECK(package_registry_keys() == had);
#endif
}

static void install_scripts() {
  const fs::path build = make_temp_folder(fs::temp_directory_path());
  auto refused = [&](const std::string& code) {
    write_file(build / "cmake_install.cmake", "if(NOT DEFINED CMAKE_INSTALL_PREFIX)\n  set(CMAKE_INSTALL_PREFIX \"/old\")\nendif()\n"
                                              "string(REGEX REPLACE \"/$\" \"\" CMAKE_INSTALL_PREFIX \"${CMAKE_INSTALL_PREFIX}\")\n" + code +
                                              "\nfile(INSTALL DESTINATION \"${CMAKE_INSTALL_PREFIX}/lib\" TYPE FILE FILES x)\n");
    return !outside_destinations(build, "/prefix").empty();
  };
  auto named = [&](const std::string& name) { return refused("file(INSTALL DESTINATION \"${CMAKE_INSTALL_PREFIX}/etc\" TYPE FILE RENAME \"" + name + "\" FILES \"/a/x.h\")"); };
  CHECK(!refused(""));
  CHECK(!named("y.h"));
  CHECK(!named("../include/y.h"));
  CHECK(!named("a\\$b.h"));
  CHECK(named("../../y.h"));
  CHECK(named("${somewhere}/y.h"));
  CHECK(refused("set(CMAKE_INSTALL_PREFIX /other)"));
  CHECK(refused("set(CMAKE_INSTALL_PREFIX \"${CMAKE_INSTALL_PREFIX}/../..\")"));
  CHECK(refused("set(CMAKE_INSTALL_PREFIX)"));
  CHECK(refused("unset(CMAKE_INSTALL_PREFIX)"));
  CHECK(refused("string(APPEND CMAKE_INSTALL_PREFIX /../..)"));
  CHECK(refused("get_filename_component(CMAKE_INSTALL_PREFIX \"${CMAKE_INSTALL_PREFIX}\" DIRECTORY)"));
  CHECK(refused("file(READ where.txt CMAKE_INSTALL_PREFIX)"));
  CHECK(refused("execute_process(COMMAND pwd OUTPUT_VARIABLE CMAKE_INSTALL_PREFIX)"));
  CHECK(refused("cmake_path(SET CMAKE_INSTALL_PREFIX /other)"));
  CHECK(refused("cmake_path(GET somewhere PARENT_PATH CMAKE_INSTALL_PREFIX)"));
  CHECK(refused("set(ENV{DESTDIR} /other)"));
  CHECK(refused("set(ENV{DESTDIR} \"${somewhere}\")"));
  CHECK(!refused("set(CMAKE_INSTALL_PREFIX \"${CMAKE_INSTALL_PREFIX}\")"));
  CHECK(!refused("file(TO_CMAKE_PATH \"${CMAKE_INSTALL_PREFIX}\" CMAKE_INSTALL_PREFIX)"));
  CHECK(!refused("if(CMAKE_INSTALL_PREFIX STREQUAL /usr)\nendif()"));
  CHECK(!refused("set(ENV{DESTDIR} \"$ENV{DESTDIR}\")"));
  CHECK(!refused("unset(ENV{DESTDIR})"));
  CHECK(!refused("execute_process(COMMAND tool -DCMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX})"));
  remove_folder(build);
}

int main() {
  using V = std::vector<std::string>;

  CHECK((shell_split(R"(g++ -DA="x y" -DB=\"q\" 'c d' "")") == V{"g++", "-DA=x y", "-DB=\"q\"", "c d", ""}));
  CHECK(mentions_path("set(X \"/a/src/x.h\")", "/a/src"));
  CHECK(!mentions_path("/a/src2/x.h", "/a/src"));
  CHECK(mentions_path("/a/src2:/a/src", "/a/src"));
  for (const char* name : {"liba.so", "liba.so.1", "/x/liba.so.1.2.3"}) CHECK(library_name(name) == "liba.so");
  CHECK(library_name("liba.1.2.dylib") == "liba.dylib");
  CHECK(library_name("liba-1.x.a") == "liba-1.x.a");
  CHECK(library_name("a2.lib") == "a2.lib");
  CHECK(is_inside("/a/b/../b/c", "/a/b"));
  CHECK(!is_inside("/a/b/../c", "/a/b"));
  CHECK(!is_inside("/a/bc", "/a/b"));
  CHECK(is_inside("/a/b", "/a/b/"));
  CHECK(!is_inside("relative", "/a/b"));

  auto c = parse_cmake("# add_library(No IMPORTED)\n#[[ add_library(No2 IMPORTED)\n]]\n"
                       "ADD_LIBRARY( \"Foo::foo\" STATIC # why\n IMPORTED)\nset(X [==[a)b]==] \"q\\\"(\" (1 2))\n");
  CHECK(c.size() == 2);
  CHECK(c.size() == 2 && c[0].name == "add_library" && c[0].line == 4);
  CHECK(c.size() == 2 && (c[0].args == V{"Foo::foo", "STATIC", "IMPORTED"}));
  CHECK(c.size() == 2 && (c[1].args == V{"X", "a)b", "q\"(", "1", "2"}));
  CHECK(parse_cmake("foo(").size() == 1);
  CHECK(parse_cmake("foo(\"abc").size() == 1);

  auto inc = include_lines("#include <a.h>\n  #  include \"b/c.h\" // x\n// #include <no.h>\n/* #include <no.h>\n"
                           "#include <no.h> */ #include <d.h>\n#include MACRO\n#include_next <e.h>\n");
  CHECK(inc.size() == 3);
  CHECK(inc.size() == 3 && inc[0].name == "a.h" && !inc[0].quoted && inc[0].line == 1);
  CHECK(inc.size() == 3 && inc[1].name == "b/c.h" && inc[1].quoted && inc[1].line == 2);
  CHECK(inc.size() == 3 && inc[2].name == "d.h" && inc[2].line == 5);

  inc = include_lines("\xef\xbb\xbf#include <a.h> // see src/*.h\nconst char* glob = \"/*.h\";\n#include <b//c.h> /* x */\n");
  CHECK(inc.size() == 2 && inc[0].name == "a.h" && inc[1].name == "b//c.h" && inc[1].line == 3);

  V command{"g++", "-DX", "-I/a", "-isystem", "/b", "-o", "x.o", "-c", "x.cpp"};
  CHECK((compile_flags(command) == V{"g++", "-DX", "-I/a", "-isystem", "/b"}));
  CHECK((include_dirs(command) == std::vector<fs::path>{"/a", "/b"}));

  V cl{"C:/VS/cl.exe", "/nologo", "/TP", "/DX", "-IC:\\a", "-external:IC:\\b c", "/Foa.obj", "/FdT.dir\\", "/FS", "-c", "x.cpp"};
  CHECK((compile_flags(cl) == V{"C:/VS/cl.exe", "/nologo", "/DX", "-IC:/a", "-external:IC:/b c"}));
  CHECK((include_dirs(compile_flags(cl)) == std::vector<fs::path>{"C:/a", "C:/b c"}));
  CHECK(msvc_style({"clang-cl"}) && !msvc_style({"/usr/bin/clang++"}) && !msvc_style({}));

  // The part of a Visual Studio project that CMake writes for one configuration.
  const std::string project = R"(
  <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='Debug|x64'">
    <ClCompile>
      <LanguageStandard>stdcpp17</LanguageStandard>
    </ClCompile>
  </ItemDefinitionGroup>
  <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='Release|x64'">
    <ClCompile>
      <AdditionalIncludeDirectories>C:\p q\include;C:\r;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
      <AdditionalOptions>%(AdditionalOptions) /external:I "C:/s t" /utf-8</AdditionalOptions>
      <ExceptionHandling>Sync</ExceptionHandling>
      <LanguageStandard>stdcpp20</LanguageStandard>
      <RuntimeLibrary>MultiThreadedDLL</RuntimeLibrary>
      <PreprocessorDefinitions>%(PreprocessorDefinitions);NDEBUG;NAME="a &amp; b"</PreprocessorDefinitions>
    </ClCompile>
    <ResourceCompile>
      <PreprocessorDefinitions>NOT_THIS</PreprocessorDefinitions>
    </ResourceCompile>
  </ItemDefinitionGroup>
  <ItemGroup>
    <ClCompile Include="C:\w\one.cpp" />
    <ClCompile Include="C:\w\two.cpp">
  </ItemGroup>)";
  auto vs = read_vcxproj(project, "cl", "Release");
  CHECK(vs.size() == 2);
  CHECK(vs.size() == 2 && vs[1].back() == "C:\\w\\two.cpp");
  CHECK(vs.size() == 2 && (compile_flags(vs[0]) == V{"cl", "-DNDEBUG", "-DNAME=\"a & b\"", "/IC:/p q/include", "/IC:/r", "/std:c++20",
                                                     "/EHsc", "/MD", "/external:I", "C:/s t", "/utf-8"}));
  CHECK(vs.size() == 2 && (include_dirs(compile_flags(vs[0])) == std::vector<fs::path>{"C:/p q/include", "C:/r", "C:/s t"}));
  CHECK(read_vcxproj(project, "cl", "MinSizeRel").empty());
  // A library that is only C has no C++ compiler, and C files have a standard of their own.
  const fs::path only_c = make_temp_folder(fs::temp_directory_path());
  std::string c_project = replace_all(project, "two.cpp", "two.c");
  c_project = replace_all(c_project, "    </ClCompile>\n    <ResourceCompile>", "      <LanguageStandard_C>stdc17</LanguageStandard_C>\n    </ClCompile>\n    <ResourceCompile>");
  write_file(only_c / "toy.vcxproj", c_project);
  write_file(only_c / "CMakeFiles/4.0/CMakeCCompiler.cmake", "set(CMAKE_C_COMPILER \"C:/vs/cl.exe\")\n");
  vs = build_commands(only_c, only_c, "Release");
  auto has = [](const V& v, const std::string& a) { return std::find(v.begin(), v.end(), a) != v.end(); };
  CHECK(vs.size() == 2 && vs[1].front() == "C:/vs/cl.exe" && vs[1].back() == "C:\\w\\two.c");
  CHECK(vs.size() == 2 && has(vs[1], "/std:c17") && !has(vs[1], "/std:c++20") && has(vs[0], "/std:c++20") && !has(vs[0], "/std:c17"));
  fs::remove_all(only_c);

  for (const auto& [line, from] : {std::pair<std::string, std::string>{"/a/b.h:3:10: fatal error: x/y.h: No such file or directory", "/a/b.h"},
                                   {"/a/b.h:3:10: fatal error: 'x/y.h' file not found", "/a/b.h"},
                                   {"C:/a (1)/b.h:3:10: fatal error: 'x/y.h' file not found", "C:/a (1)/b.h"},
                                   {"C:/a (1)/b.h(3,10): fatal error C1083: Cannot open include file: 'x/y.h': No such file or directory", "C:/a (1)/b.h"},
                                   {"C:/a/b.h(3): fatal error C1083: Cannot open include file: 'x/y.h': No such file or directory", "C:/a/b.h"},
                                   {"C:/a/b.h(3,10): fatal error: 'x/y.h' file not found", "C:/a/b.h"}}) {
    auto m = missing_file("b.cpp\n" + line + "\n");
    CHECK(m.name == "x/y.h" && m.from.generic_string() == from && m.number == 3);
  }
  CHECK(missing_file("C:/a/b.h(3,10): error C2065: 'x': undeclared identifier\n").name.empty());

  // Makefiles for MinGW put the include folders in a file. The build folder has
  // been moved since.
  const fs::path moved = make_temp_folder(fs::temp_directory_path());
  write_file(moved / "sub/dirs.rsp", "-I/a -isystem \"/b c\"");
  write_file(moved / "compile_commands.json",
             "[{\n  \"directory\": \"/old/build/sub\",\n  \"command\": \"g++ -DX @dirs.rsp @none.rsp -c x.cpp\",\n}]\n");
  CHECK((read_compile_commands(moved / "compile_commands.json", "/old/build", "Release") ==
         std::vector<V>{{"g++", "-DX", "-I/a", "-isystem", "/b c", "@none.rsp", "-c", "x.cpp"}}));
  write_file(moved / "compile_commands.json",
             "[{\n  \"command\": \"g++ -DCMAKE_INTDIR=\\\\\\\"Debug\\\\\\\" -c x.cpp\",\n},\n"
             "{\n  \"command\": \"g++ -DCMAKE_INTDIR=\\\\\\\"Release\\\\\\\" -O3 -c x.cpp\",\n}]\n");
  CHECK((read_compile_commands(moved / "compile_commands.json", "/old/build", "Release") ==
         std::vector<V>{{"g++", "-DCMAKE_INTDIR=\"Release\"", "-O3", "-c", "x.cpp"}}));
  // CMake 3.20 with Ninja writes them like this.
  write_file(moved / "compile_commands.json",
             "[{\n  \"directory\": \"/old/build\",\n  \"command\": \"g++ -Igen -isystem x/y -I/a -c x.cpp\",\n}]\n");
  CHECK((read_compile_commands(moved / "compile_commands.json", "/old/build", "Release") ==
         std::vector<V>{{"g++", "-I/old/build/gen", "-isystem", "/old/build/x/y", "-I/a", "-c", "x.cpp"}}));
  fs::remove_all(moved);

  // What cl writes on a western Windows for a folder with Turkish letters.
  CHECK(printable("a::b\r\n::c\n \t::d ##[e]\rf\x1b[1m\n") == "a::b\n- ::c\n \t- ::d # #[e]?f?[1m\n");
  CHECK(printable("\xc2\xa0::a\n\xc3\xa7 b::") == "\xc2\xa0- ::a\n\xc3\xa7 b::");
  CHECK(valid_utf8("a\xe7 \xc3\xa7\xff") == "a? \xc3\xa7?");
  CHECK(same_except_letters("c:/?ig/toy.h", "c:/\xc3\xa7\xc4\xb1g/toy.h"));
  CHECK(!same_except_letters("c:/?ig/toy.h", "c:/\xc3\xa7\xc4\xb1g/tox.h"));
  CHECK(!same_except_letters("c:/ab/toy.h", "c:/ac/toy.h"));
  CHECK(!same_except_letters("c:/ab", "c:/\xc3\xa7"));
  const MissingFile garbled = missing_file(valid_utf8("c:\\\xe7ig\\toy.h(3): fatal error C1083: Cannot open include file: 'part.h': No such file or directory"));
  CHECK(garbled.name == "part.h" && garbled.number == 3);

  CHECK((targets_not_found("  The link interface of target \"A::a\" contains:\n\n    B::b\n\n  but the target was not\n  found.") == V{"B::b"}));

  CHECK((targets_not_found("  Error evaluating generator expression:\n\n    $<TARGET_PROPERTY:A::a,TYPE>\n\n  Target \"A::a\" not found.\n") == V{"A::a"}));

  Report r;
  r.usable = {"a::a"};
  r.add({Level::Error, "k", "s\"\\", "50%\nline", {"bad \xff\xc3 byte \xc3\xa7", "\x01"}});
  std::ostringstream js, an;
  print_json(js, {r});
  CHECK(contains(js.str(), R"("subject": "s\"\\")"));
  CHECK(contains(js.str(), "bad \\ufffd\\ufffd byte \xc3\xa7\", \"\\u0001\""));
  print_annotations(an, {r});
  CHECK(an.str() == "::error title=k::s\"\\: 50%25%0Aline\n");
  Report stopped;
  stopped.stopped = "x";
  CHECK(exit_code({r, stopped}) == 1);
  CHECK(exit_code({stopped}) == 2);

  CHECK((archives_that_need("/usr/bin/ld: /p/liba.a(a.o): in function `a()':\na.cpp:(.text+0x5): undefined reference to `x()'\n"
                             "/usr/bin/ld: /p/libb.a(b.o): in function `b()':\nb.cpp:(.text+0x5): undefined reference to `y()'\n", "y()") ==
         std::vector<std::string>{"/p/libb.a"}));
  CHECK((archives_that_need("ld.lld: error: undefined symbol: x()\n>>> referenced by a.cpp\n>>>               a.o:(a()) in archive /p/liba.a\n"
                             "ld.lld: error: undefined symbol: y()\n>>> referenced by b.cpp\n>>>               b.o:(b()) in archive /p/libb.a\n", "x()") ==
         std::vector<std::string>{"/p/liba.a"}));
  CHECK((undefined_symbols("a.cpp:(.text+0x5): undefined reference to `foo(int)'\nld.lld: error: undefined symbol: bar\n") ==
         V{"bar", "foo(int)"}));
  CHECK((undefined_symbols("Undefined symbols for architecture arm64:\n  \"foo(int)\", referenced from:\n      toy() in libtoy.a[2](toy.o)\n"
                           "  \"_bar\", referenced from:\n") == V{"bar", "foo(int)"}));
  CHECK((undefined_symbols("toy.lib(toy.obj) : error LNK2019: unresolved external symbol \"int __cdecl foo(int)\" (?foo@@YAHH@Z) "
                           "referenced in function \"int __cdecl toy(void)\"\nx.obj : error LNK2001: unresolved external symbol bar\n") ==
         V{"bar", "int __cdecl foo(int)"}));
  CHECK((missing_libraries("/usr/bin/ld: cannot find -lfoo: No such file or directory\n/usr/bin/ld: cannot find -lbar\n") == V{"-lbar", "-lfoo"}));
  CHECK((missing_libraries("ld.lld: error: unable to find library -lfoo\nld: library not found for -lbar\nld: library 'baz' not found\n") ==
         V{"-lbar", "-lbaz", "-lfoo"}));
  CHECK((missing_libraries("LINK : fatal error LNK1181: cannot open input file 'foo.lib'\n") == V{"foo.lib"}));
  CHECK((missing_libraries("gmake[2]: *** No rule to make target '/a b/lib/libfoo.a', needed by 'use0'.  Stop.\n"
                           "ninja: error: '/a/libbar.so.2', needed by 'use0', missing and no known rule to make it\n") == V{"/a b/lib/libfoo.a", "/a/libbar.so.2"}));
  CHECK(missing_libraries("ninja: error: '/a/x.map', needed by 'use0', missing and no known rule to make it\n"
                          "/usr/bin/ld: warning: cannot find entry symbol _start\nCMake Error: cannot find it\n").empty());
  const auto needed = needed_libraries("/usr/bin/ld: warning: libb.so.3, needed by /a/lib/liba.so, not found (try using -rpath or -rpath-link)\n");
  CHECK(needed.size() == 1 && needed[0].name == "libb.so.3" && needed[0].by == "/a/lib/liba.so");
  CHECK(plain_name("a::b<int, x::y>::foo(int, z::w)") == "foo");
  CHECK(plain_name("int __cdecl foo<int>(int)") == "foo");
  CHECK(plain_name("bar") == "bar");
  CHECK(plain_name("vtable for a::Foo") == "vtable for a::Foo");
  CHECK(plain_name("a::name[abi:cxx11](int)") == "name");
  CHECK(plain_name("std::ostream& a::operator<< <int>(std::ostream&, a::B<int> const&)") == "operator<<");
  CHECK(plain_name("a::B::operator()(int) const") == "operator()");
  CHECK(plain_name("a::B::operator bool() const") == "bool");
  CHECK(plain_name("my_operator(int)") == "my_operator");
  CHECK(outer_scope("std::ostream& a::operator<< <int>(std::ostream&, a::B<int> const&)") == "a");
  CHECK(outer_scope("void __cdecl a::b::foo(class c::D &)") == "a");
  CHECK(outer_scope("char const *const a::text") == "a");
  CHECK(outer_scope("foo(a::b)").empty());
  CHECK(has_word("a.h core.h", "core.h"));
  CHECK(!has_word("a.h score.h core.hpp", "core.h"));

  CHECK(private_header("foo/detail/x.h"));
  CHECK(private_header("foo/_impl/x.h"));
  CHECK(!private_header("foo/details.h"));
  CHECK(third_party("_deps/eigen-src/Eigen/Core"));

  const PcFile pc = parse_pc("# a comment\r\nprefix=/usr\r\nlibdir = ${prefix}/lib # more\nx=${late}\nlate=1\nLibs: -L${libdir} \\\n -ltoy\nVersion : 1.2\nCFLAGS: -I${pcfiledir}/x -DA=$${b}\n");
  CHECK(pc.variables.at("prefix") == "/usr" && pc.variables.at("libdir") == "${prefix}/lib");
  CHECK(pc.fields.at("libs") == "-L${libdir}   -ltoy" && pc.fields.at("version") == "1.2" && pc.fields.count("cflags"));
  CHECK(pc.undefined == std::vector<std::string>{"late"});
  CHECK(parse_pc("").fields.empty() && parse_pc("\\").fields.empty() && parse_pc("=\n:\n${\n").fields.empty());
  const PcFlags f = read_pc_flags("-I/a\\ b -isystem /c -L /d -L/e -ltoy -l part -pthread /f/libx.a -framework Cocoa\n");
  CHECK((f.include_dirs == std::vector<std::string>{"/a b", "/c"} && f.library_dirs == std::vector<std::string>{"/d", "/e"}));
  CHECK((f.libraries == std::vector<std::string>{"toy", "part"} && f.all.size() == 13));
  CHECK(read_pc_flags("-l").libraries.empty() && read_pc_flags("-I").include_dirs.empty() && read_pc_flags("\n").all.empty());
  CHECK((read_pc_flags("pkgconf: warning: -x\n/usr/bin/pkgconf:6: Warning: y\n-la\n").all == std::vector<std::string>{"-la"}));
  for (const char* bad : {"-o /x", "-I/a -fplugin=/x.so", "-Wl,-Map=/x", "-Wl,-z,now,-o,/x", "-Wl,--plugin,/x.so", "@/x", "-MF /x", "-Xlinker -o", "-B/x", "-specs=/x", "-Wp,-MMD,/x", "-Wl,--error-handling-script=/x", "-fdiagnostics-add-output=sarif:file=/x", "-Wl,--time-trace=/x", "-Wl,--why-extract=/x"}) CHECK(!unsafe_option(read_pc_flags(bad)).empty());
  for (const char* good : {"-I/a -DX=1 -pthread -L/b -lb", "-Wl,-rpath,/x -Wl,-z,now -Wl,--as-needed -Wl,-framework,Cocoa", "-framework Cocoa -std=c++20 -fopenmp -mavx2", "-Wl,-Bsymbolic -Wl,--no-undefined -include /x.h"}) CHECK(unsafe_option(read_pc_flags(good)).empty());
  CHECK(contains(left_unfilled("version", "@V@"), "@V@") && contains(left_unfilled("libs", "-la;-lb"), "semicolons"));
  CHECK(contains(left_unfilled("libs", "-lA::b"), "target") && contains(left_unfilled("libs", "-l/usr/lib/liba.so"), "full path"));
  CHECK(contains(left_unfilled("libs", "-L/x -l"), "without a name") && contains(left_unfilled("cflags", "$<1:x>"), "generator"));
  CHECK(left_unfilled("libs", "-Wl,-rpath,@loader_path/../lib -ltoy").empty() && left_unfilled("description", "a@b.org; c@d.org a::b").empty());

#ifndef _WIN32
  CHECK(run({"sh", "-c", "echo out; echo err >&2; exit 3"}, "/", 10).code == 3);
  CHECK(run({"sh", "-c", "echo out; echo err >&2"}, "/", 10).output == "out\nerr\n");
  auto slow = run({"sh", "-c", "sleep 30 & sleep 30"}, "/", 1);
  CHECK(slow.timed_out && !slow.ok());
  // A child that keeps the pipe open must not block the parent.
  CHECK(run({"sh", "-c", "sleep 30 & echo done"}, "/", 10).output == "done\n");
  CHECK(run({"sh", "-c", "head -c 3000000 /dev/zero"}, "/", 20).output.size() == 3000000);
  // A program in the folder where it would run, with that folder in PATH.
  const fs::path here = make_temp_folder(fs::temp_directory_path());
  write_file(here / "rsc-planted", "#!/bin/sh\necho planted\n");
  fs::permissions(here / "rsc-planted", fs::perms::owner_all);
  const std::string path = get_env("PATH");
  set_env("PATH", ".::" + path);
  CHECK(run({"rsc-planted"}, here, 10).code == 127);
  set_env("PATH", here.string() + ":" + path);
  CHECK(run({"rsc-planted"}, "/", 10).output == "planted\n");
  set_env("PATH", path);
  CHECK(remove_folder(here) && !fs::exists(here));
#endif
  long_output();
  doubled_variable();
  install_scripts();
  copied_links();
  windows_registry();
  CHECK(run({"no-such-program-here"}, fs::current_path(), 10).code == 127);
  CHECK(trim(run({"cmake", "-E", "echo", "a b", "c\"d\\"}, fs::current_path(), 20).output) == "a b c\"d\\");
  CHECK(run({"cmake", "-E", "false"}, fs::current_path(), 20).code == 1);
  auto sleepy = run({"cmake", "-E", "sleep", "20"}, fs::current_path(), 1);
  CHECK(sleepy.timed_out && !sleepy.ok());

  if (!failures) std::cout << "ok\n";
  return failures ? 1 : 0;
}
