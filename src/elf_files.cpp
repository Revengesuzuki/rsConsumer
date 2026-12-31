// SPDX-License-Identifier: GPL-3.0-or-later
#include "elf_files.h"

#include <algorithm>
#include <cstdint>
#include <fstream>

namespace {

// Reads little-endian numbers. What lies behind the end of the file is 0. Files
// with debug information can be large, so only the parts that are asked for are read.
class Bytes {
 public:
  explicit Bytes(const fs::path& p) : in_(p, std::ios::binary) {}
  std::uint64_t number(std::uint64_t at, int size) {
    std::uint64_t n = 0;
    for (int i = size; i-- > 0;) n = n << 8 | static_cast<unsigned char>(byte(at + static_cast<std::uint64_t>(i)));
    return n;
  }
  std::string text(std::uint64_t at) {
    std::string out;
    for (char c; out.size() < 65536 && (c = byte(at + out.size())) != 0;) out += c;
    return out;
  }

 private:
  char byte(std::uint64_t at) {
    if (at / kPart != part_) {
      part_ = at / kPart;
      data_.assign(kPart, '\0');
      in_.clear();
      // More than any file has, and seekg takes a signed number.
      if (at < std::uint64_t(1) << 60 && in_.seekg(static_cast<std::streamoff>(part_ * kPart))) in_.read(data_.data(), kPart);
    }
    return data_[at % kPart];
  }
  static constexpr std::uint64_t kPart = 16384;
  std::ifstream in_;
  std::string data_;
  std::uint64_t part_ = ~std::uint64_t(0);
};

}  // namespace

std::optional<ElfFile> read_elf(const fs::path& p) {
  char start[6] = {};
  std::ifstream(p, std::ios::binary).read(start, sizeof start);
  if (std::string_view(start, 4) != "\x7f" "ELF" || start[5] != 1) return {};
  Bytes file(p);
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
  for (std::uint64_t at = dynamic.offset; at - dynamic.offset < std::min<std::uint64_t>(dynamic.size, 1 << 20); at += 2 * static_cast<std::uint64_t>(word)) {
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
