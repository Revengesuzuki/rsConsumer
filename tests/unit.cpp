// SPDX-License-Identifier: GPL-3.0-or-later
#include <iostream>

#include "check.h"
#include "cmake_files.h"
#include "includes.h"
#include "process.h"

static int failures = 0;

#define CHECK(x)                                                        \
  do {                                                                  \
    if (!(x)) {                                                         \
      std::cerr << "line " << __LINE__ << ": " << #x << " is false\n"; \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

int main() {
  using V = std::vector<std::string>;

  CHECK((shell_split(R"(g++ -DA="x y" -DB=\"q\" 'c d' "")") == V{"g++", "-DA=x y", "-DB=\"q\"", "c d", ""}));
  CHECK(mentions_path("set(X \"/a/src/x.h\")", "/a/src"));
  CHECK(!mentions_path("/a/src2/x.h", "/a/src"));
  CHECK(mentions_path("/a/src2:/a/src", "/a/src"));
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

  V command{"g++", "-DX", "-I/a", "-isystem", "/b", "-o", "x.o", "-c", "x.cpp"};
  CHECK((compile_flags(command) == V{"g++", "-DX", "-I/a", "-isystem", "/b"}));
  CHECK((include_dirs(command) == std::vector<fs::path>{"/a", "/b"}));

  CHECK((targets_not_found("  The link interface of target \"A::a\" contains:\n\n    B::b\n\n  but the target was not\n  found.") == V{"B::b"}));

  CHECK(private_header("foo/detail/x.h"));
  CHECK(private_header("foo/_impl/x.h"));
  CHECK(!private_header("foo/details.h"));
  CHECK(third_party("_deps/eigen-src/Eigen/Core"));

  CHECK(run({"sh", "-c", "echo out; echo err >&2; exit 3"}, "/", 10).code == 3);
  CHECK(run({"sh", "-c", "echo out; echo err >&2"}, "/", 10).output == "out\nerr\n");
  CHECK(run({"no-such-program-here"}, "/", 10).code == 127);
  auto slow = run({"sh", "-c", "sleep 30 & sleep 30"}, "/", 1);
  CHECK(slow.timed_out && !slow.ok());
  // A child that keeps the pipe open must not block the parent.
  CHECK(run({"sh", "-c", "sleep 30 & echo done"}, "/", 10).output == "done\n");
  CHECK(run({"sh", "-c", "head -c 3000000 /dev/zero"}, "/", 20).output.size() == 3000000);

  if (!failures) std::cout << "ok\n";
  return failures ? 1 : 0;
}
