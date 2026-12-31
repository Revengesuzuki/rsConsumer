// SPDX-License-Identifier: GPL-3.0-or-later
// Damages files at random and gives them to everything that reads files or the
// output of a compiler: damaged SEED TRIES SCRATCH_FILE FILES...
// Not a part of the build. For GCC, in the top folder:
//   g++ -std=c++20 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -D_GLIBCXX_ASSERTIONS
//     -DRSCONSUMER_VERSION='"x"' -Isrc tests/audit/damaged.cpp $(ls src/*.cpp | grep -v 'main\|windows') -o damaged
#include <iostream>
#include <random>

#include "check.h"
#include "cmake_files.h"
#include "commands.h"
#include "compiler.h"
#include "elf_files.h"
#include "header_files.h"
#include "pkgconfig.h"
int main(int c, char** v) {
  std::mt19937 r(atoi(v[1]));
  int n = atoi(v[2]);
  fs::path t = v[3];
  size_t k = 0;
  const char* bits[] = {"\"", "[[", "]]", "[=[", "(",    ")",   "\\",  "#",    "/*", "*/",      "\n",         "${",
                        "}",  "$<", ">",  ";",   "R\"(", ")\"", "\0x", "\xff", "@",  "include", "#include <", "::"};
  for (int a = 4; a < c; ++a) {
    const std::string s = read_file(v[a]);
    for (int i = 0; i < n; ++i) {
      std::string m = s;
      int e = 1 + r() % 8;
      for (int j = 0; j < e && !m.empty(); ++j) {
        size_t at = r() % std::min<size_t>(m.size(), r() % 3 ? 4096 : m.size());
        switch (r() % 5) {
          case 0:
            m[at] = char(r());
            break;
          case 1:
            m.erase(at, r() % 64);
            break;
          case 2:
            m.insert(at, bits[r() % 24]);
            break;
          case 3:
            m.resize(at);
            break;
          default:
            for (int q = 0; q < 8 && at + q < m.size(); ++q) m[at + q] = r() % 2 ? char(0xff) : char(r());
        }
      }
      write_file(t, m);
      if (auto x = read_elf(t)) k += x->needed.size();
      if (s.size() < 300000) {
        for (auto& x : parse_cmake(m)) k += x.args.size();
        k += cmake_code(m).size();
        k += include_lines(m).size();
        k += shell_split(m).size();
        const auto pc = parse_pc(m);
        k += pc.fields.size() + pc.undefined.size() + left_unfilled("libs", m).size();
        const auto flags = read_pc_flags(m);
        k += flags.all.size() + flags.libraries.size() + unsafe_option(flags).size();
        k += valid_utf8(m).size();
        k += read_compile_commands(t, "/x", "Release").size();
        k += missing_file(m).name.size();
        k += targets_not_found(m).size() + undefined_symbols(m).size() + missing_libraries(m).size() +
             needed_libraries(m).size();
      }
    }
  }
  std::cout << "ok " << k << "\n";
}
