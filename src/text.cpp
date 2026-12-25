// SPDX-License-Identifier: GPL-3.0-or-later
#include "run.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

void write_file(const fs::path& p, std::string_view text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  out.flush();
  if (!out) throw std::runtime_error("cannot write " + p.generic_string());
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

#ifdef _WIN32
// Backslashes are part of paths here and escape only a quote.
static std::vector<std::string> split_command(std::string_view s) {
  std::vector<std::string> out;
  std::string cur;
  bool quote = false, have = false;
  for (size_t i = 0; i < s.size(); ++i) {
    size_t slashes = 0;
    while (i < s.size() && s[i] == '\\') ++slashes, ++i;
    const bool before_quote = i < s.size() && s[i] == '"';
    cur.append(before_quote ? slashes / 2 : slashes, '\\');
    have = have || slashes;
    if (i >= s.size()) break;
    if (before_quote) {
      if (slashes % 2)
        cur += '"';
      else
        quote = !quote;
      have = true;
    } else if (!quote && (s[i] == ' ' || s[i] == '\t')) {
      if (have) out.push_back(cur);
      cur.clear();
      have = false;
    } else {
      cur += s[i];
      have = true;
    }
  }
  if (have) out.push_back(cur);
  return out;
}

// Makefiles for MinGW get short names, such as A_B~1, for folders with spaces.
static std::string without_short_name(std::string arg) {
  if (!contains(arg, "~")) return arg;
  const size_t start = arg.starts_with("-I") ? 2 : 0;
  std::error_code ec;
  if (fs::is_directory(arg.substr(start), ec)) arg.replace(start, arg.npos, real_path(arg.substr(start)).generic_string());
  return arg;
}
#else
static std::string without_short_name(std::string arg) { return arg; }
static std::vector<std::string> split_command(std::string_view s) { return shell_split(s); }
#endif

// The value of "key": "value" in a line of JSON.
static bool json_value(const std::string& line, std::string_view key, std::string& value) {
  const std::string head = "\"" + std::string(key) + "\": \"";
  size_t at = line.find(head);
  if (at == line.npos) return false;
  value.clear();
  for (size_t i = at + head.size(); i < line.size() && line[i] != '"'; ++i) {
    if (line[i] == '\\' && i + 1 < line.size()) ++i;
    value += line[i];
  }
  return true;
}

std::vector<std::vector<std::string>> read_compile_commands(const fs::path& p, const fs::path& build) {
  std::vector<std::vector<std::string>> out;
  std::string directory, command;
  for (const auto& line : split_lines(read_file(p))) {
    if (json_value(line, "directory", directory)) continue;
    if (!json_value(line, "command", command)) continue;
    std::vector<std::string> args;
    for (auto& a : split_command(command)) {
      // Makefiles for MinGW keep the include folders in a file.
      if (a.size() > 1 && a[0] == '@') {
        const fs::path below = fs::path(directory).lexically_relative(build);
        const std::string text = read_file(p.parent_path() / below / a.substr(1));
        if (!text.empty()) {
          for (auto& more : shell_split(text)) args.push_back(without_short_name(std::move(more)));
          continue;
        }
      }
      args.push_back(without_short_name(std::move(a)));
    }
    out.push_back(std::move(args));
  }
  return out;
}

bool mentions_path(std::string_view text, std::string_view path) {
  if (path.empty()) return false;
  auto name_char = [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
  };
  for (size_t at = 0; (at = text.find(path, at)) != text.npos; ++at) {
    size_t end = at + path.size();
    if (end == text.size() || !name_char(text[end])) return true;
  }
  return false;
}

bool is_inside(const fs::path& child, const fs::path& parent) {
  fs::path c = child.lexically_normal(), p = parent.lexically_normal();
  if (!p.has_filename()) p = p.parent_path();
  auto [pi, ci] = std::mismatch(p.begin(), p.end(), c.begin(), c.end());
  return pi == p.end();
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
