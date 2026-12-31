// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

std::string read_file(const fs::path& p) {
  constexpr size_t part = 1 << 20;
  std::ifstream in(p, std::ios::binary);
  std::string out;
  while (in && out.size() < kMostOfAFile) {
    const size_t had = out.size();
    out.resize(had + part);
    in.read(out.data() + had, part);
    out.resize(had + static_cast<size_t>(in.gcount()));
  }
  return out;
}

void write_file(const fs::path& p, std::string_view text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  out.flush();
  if (!out) throw std::runtime_error("cannot write " + p.generic_string());
}

std::string get_env(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

void add_output(std::string& output, const char* text, size_t size) {
  constexpr size_t start = 16 << 20, most = 64 << 20;
  output.append(text, size);
  if (output.size() > most) output.replace(start, output.size() - 2 * start, "\n[...]\n");
}

std::vector<std::string> split_lines(std::string_view s) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start < s.size()) {
    size_t end = s.find('\n', start);
    if (end == s.npos) end = s.size();
    std::string_view line = s.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    out.emplace_back(line);
    start = end + 1;
  }
  return out;
}

std::string trim(std::string_view s) {
  auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return std::string(s);
}

std::string lower(std::string_view s) {
  std::string out(s);
  // ASCII only. The user's locale must not change how file names compare.
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return out;
}

bool contains(std::string_view s, std::string_view part) { return s.find(part) != s.npos; }

size_t utf8_length(std::string_view s, size_t i) {
  const auto c = static_cast<unsigned char>(s[i]);
  if (c < 0x80) return 1;
  const size_t n = c >= 0xc2 && c < 0xe0 ? 2 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
  if (!n || i + n > s.size()) return 0;
  for (size_t k = 1; k < n; ++k)
    if ((static_cast<unsigned char>(s[i + k]) & 0xc0) != 0x80) return 0;
  // No overlong forms, surrogates or values above U+10FFFF.
  const auto d = static_cast<unsigned char>(s[i + 1]);
  return (c == 0xe0 && d < 0xa0) || (c == 0xed && d >= 0xa0) || (c == 0xf0 && d < 0x90) || (c == 0xf4 && d >= 0x90) ? 0 : n;
}

std::string valid_utf8(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    const size_t n = utf8_length(s, i);
    out += n ? s.substr(i, n) : "?";
    i += n ? n : 1;
  }
  return out;
}

std::string printable(std::string_view s) {
  std::string out;
  bool visible = false;  // something other than blanks was in this line
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') continue;
    if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) {
      out += '?';
      visible = true;
    } else {
      if (!visible && s.substr(i, 2) == "::") out += "- ";
      if (i > 0 && s[i - 1] == '#' && s.substr(i, 2) == "#[") out += ' ';
      out += s[i];
      visible = c != '\n' && (visible || (c > 0x20 && c < 0x7f));
    }
  }
  return out;
}

bool same_except_letters(std::string_view written, std::string_view exact) {
  size_t i = 0, k = 0;
  while (i < written.size() && k < exact.size()) {
    const size_t n = utf8_length(exact, k);
    if (n < 2 && written[i] != exact[k]) return false;
    i += std::max<size_t>(utf8_length(written, i), 1);
    k += std::max<size_t>(n, 1);
  }
  return i == written.size() && k == exact.size();
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
  if (from.empty()) return s;
  for (size_t at = 0; (at = s.find(from, at)) != s.npos; at += to.size())
    s.replace(at, from.size(), to);
  return s;
}

std::string join(const std::vector<std::string>& v, std::string_view sep) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) out += sep;
    out += v[i];
  }
  return out;
}

std::vector<std::string> shell_split(std::string_view s) {
  std::vector<std::string> out;
  std::string cur;
  bool have = false;
  char quote = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (quote) {
      if (c == quote) {
        quote = 0;
      } else if (quote == '"' && c == '\\' && i + 1 < s.size() &&
                 contains("\"\\$`", std::string_view(&s[i + 1], 1))) {
        cur += s[++i];
      } else {
        cur += c;
      }
    } else if (c == '\'' || c == '"') {
      quote = c;
      have = true;
    } else if (c == '\\' && i + 1 < s.size()) {
      cur += s[++i];
      have = true;
    } else if (std::isspace(static_cast<unsigned char>(c))) {
      if (have) out.push_back(cur);
      cur.clear();
      have = false;
    } else {
      cur += c;
      have = true;
    }
  }
  if (have) out.push_back(cur);
  return out;
}

bool name_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool has_word(std::string_view text, std::string_view word) {
  if (word.empty()) return false;
  for (size_t at = 0; (at = text.find(word, at)) != text.npos; ++at)
    if (const size_t end = at + word.size(); (at == 0 || !name_char(text[at - 1])) && (end == text.size() || !name_char(text[end]))) return true;
  return false;
}

bool mentions_path(std::string_view text, std::string_view path) {
  if (path.empty()) return false;
  for (size_t at = 0; (at = text.find(path, at)) != text.npos; ++at) {
    size_t end = at + path.size();
    if (end == text.size() || !(name_char(text[end]) || text[end] == '-')) return true;
  }
  return false;
}

bool is_inside(const fs::path& child, const fs::path& parent) {
  fs::path c = child.lexically_normal(), p = parent.lexically_normal();
  if (!p.has_filename()) p = p.parent_path();
  auto [pi, ci] = std::mismatch(p.begin(), p.end(), c.begin(), c.end());
  return pi == p.end();
}

bool is_file(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

std::vector<fs::path> list_files(const fs::path& root) {
  std::vector<fs::path> out;
  std::error_code ec;
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
  while (!ec && it != end) {
    std::error_code type_ec;
    if (it->is_regular_file(type_ec)) out.push_back(it->path());
    it.increment(ec);
  }
  std::sort(out.begin(), out.end());
  return out;
}
