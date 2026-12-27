// SPDX-License-Identifier: GPL-3.0-or-later
#include "elf_files.h"

#include <algorithm>
#include <cstdint>
#include <fstream>

namespace {

// Reads little-endian numbers. What lies behind the end of the file is 0.
struct Bytes {
  std::string data;
  std::uint64_t number(std::uint64_t at, int size) const {
    std::uint64_t n = 0;
    if (at > data.size() || data.size() - at < static_cast<size_t>(size)) return 0;
    for (int i = size; i-- > 0;) n = n << 8 | static_cast<unsigned char>(data[at + i]);
    return n;
  }
  std::string text(std::uint64_t at) const { return at < data.size() ? data.c_str() + at : std::string(); }
};

}  // namespace

std::optional<ElfFile> read_elf(const fs::path& p) {
  char start[6] = {};
  std::ifstream(p, std::ios::binary).read(start, sizeof start);
  if (std::string_view(start, 4) != "\x7f" "ELF" || start[5] != 1) return {};
  const Bytes file{read_file(p)};
  const bool wide = start[4] == 2;
  const int word = wide ? 8 : 4;
  const auto type = file.number(16, 2);
  if (type != 2 && type != 3) return {};  // neither a program nor a shared object
  ElfFile out;
  out.program = type == 2;

  struct Part {
    std::uint64_t address, offset, size;
  };
  std::vector<Part> loaded;
  Part dynamic{0, 0, 0};
  const std::uint64_t table = file.number(wide ? 32 : 28, word), entry = file.number(wide ? 54 : 42, 2), count = file.number(wide ? 56 : 44, 2);
  for (std::uint64_t i = 0; i < count; ++i) {
    const std::uint64_t at = table + i * entry;
    const Part part{file.number(at + (wide ? 16 : 8), word), file.number(at + (wide ? 8 : 4), word), file.number(at + (wide ? 32 : 16), word)};
    const auto kind = file.number(at, 4);
    if (kind == 1) loaded.push_back(part);
    if (kind == 2) dynamic = part;
    if (kind == 3) out.program = true;  // it names the loader
  }

  std::uint64_t strings = 0;
  std::vector<std::uint64_t> needed, rpath, runpath;
  for (std::uint64_t at = dynamic.offset; at + 2 * word <= dynamic.offset + dynamic.size && at < file.data.size(); at += 2 * word) {
    const auto tag = file.number(at, word), value = file.number(at + word, word);
    if (tag == 0) break;
    if (tag == 1) needed.push_back(value);
    if (tag == 5) strings = value;
    if (tag == 15) rpath.push_back(value);
    if (tag == 29) runpath.push_back(value);
  }
  for (const auto& l : loaded)
    if (strings >= l.address && strings - l.address < l.size) {
      strings = strings - l.address + l.offset;
      break;
    }
  for (const auto n : needed) out.needed.push_back(file.text(strings + n));
  out.old_rpath = runpath.empty() && !rpath.empty();
  for (const auto n : runpath.empty() ? rpath : runpath) {
    const std::string all = file.text(strings + n);
    for (size_t from = 0; from <= all.size();) {
      const size_t end = std::min(all.find(':', from), all.size());
      if (end > from) out.search.push_back(all.substr(from, end - from));
      from = end + 1;
    }
  }
  return out;
}
