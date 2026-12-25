// SPDX-License-Identifier: GPL-3.0-or-later
#include "includes.h"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>

namespace {

constexpr size_t kMaxEntries = 6;   // headers tried for one missing file
constexpr size_t kMaxCommands = 6;  // targets tried for one header
constexpr int kCompileTimeout = 120;

bool any_part(const fs::path& p, std::initializer_list<std::string_view> names) {
  for (const auto& part : p) {
    std::string s = lower(part.string());
    if (std::find(names.begin(), names.end(), s) != names.end()) return true;
  }
  return false;
}

bool main_header(const fs::path& p) {
  std::string e = lower(p.extension().string());
  return e == ".h" || e == ".hh" || e == ".hpp" || e == ".hxx" || e == ".h++";
}

bool header_like(const fs::path& p) {
  std::string e = lower(p.extension().string());
  return main_header(p) || e == ".inl" || e == ".ipp" || e == ".tpp" || e == ".tcc" || e == ".txx" ||
         e == ".inc" || e == ".def" || e.empty();
}

struct Compiler {
  const Workspace& ws;

  RunResult preprocess(const std::vector<std::string>& command, const fs::path& header) const {
    auto args = command;
    args.insert(args.end(), {"-w", "-E", "-o", "/dev/null", "-x", "c++", header.string()});
    return run(args, ws.root(), kCompileTimeout);
  }

  RunResult compile(const std::vector<std::string>& command, const fs::path& header, const char* lang) const {
    auto args = command;
    args.insert(args.end(), {"-w", "-fsyntax-only", "-include", header.string(), "-x", lang, "/dev/null"});
    return run(args, ws.root(), kCompileTimeout);
  }

  std::vector<fs::path> system_dirs(const std::vector<std::string>& command) const {
    auto args = command;
    args.insert(args.end(), {"-E", "-v", "-o", "/dev/null", "-x", "c++", "/dev/null"});
    std::vector<fs::path> out;
    bool in = false;
    for (const auto& l : split_lines(run(args, ws.root(), kCompileTimeout).output)) {
      if (l.starts_with("#include <...>"))
        in = true;
      else if (l.starts_with("End of search list"))
        in = false;
      else if (in)
        out.emplace_back(trim(l));
    }
    return out;
  }
};

struct MissingFile {
  std::string name;
  std::string line;  // the compiler's message
  fs::path from;     // the header that asked for it
};

// GCC: "file:1:10: fatal error: x.h: No such file or directory"
// Clang: "file:1:10: fatal error: 'x.h' file not found"
// Clang, if <> should have been "": "error: 'x.h' file not found with <angled> include"
MissingFile missing_file(const std::string& output) {
  constexpr std::string_view key = "error: ";
  for (const auto& l : split_lines(output)) {
    size_t at = l.find(key);
    if (at == l.npos) continue;
    std::string rest = l.substr(at + key.size());
    fs::path from = fs::path(l.substr(0, l.find(':'))).lexically_normal();
    if (size_t end = rest.find(": No such file"); end != rest.npos) return {rest.substr(0, end), l, from};
    if (size_t end = rest.find("' file not found"); end != rest.npos && rest[0] == '\'')
      return {rest.substr(1, end - 1), l, from};
    return {};
  }
  return {};
}

std::string first_error(const std::string& output) {
  for (const auto& l : split_lines(output))
    if (contains(l, "error:")) return l;
  return {};
}

bool same_or_below(const std::string& path, const std::string& name) {
  return path == name || (path.size() > name.size() && path.ends_with(name) && path[path.size() - name.size() - 1] == '/');
}

std::string without_dots(std::string name) {
  name = fs::path(name).lexically_normal().generic_string();
  while (name.starts_with("../")) name.erase(0, 3);
  return name;
}

// Files the author has, by file name.
using FileIndex = std::unordered_map<std::string, std::vector<std::string>>;

FileIndex index_files(const std::vector<std::pair<fs::path, std::string>>& roots) {
  FileIndex out;
  for (const auto& [root, label] : roots)
    for (const auto& p : list_files(root)) {
      std::string rel = p.lexically_relative(root).generic_string();
      if (rel.starts_with(".git/")) continue;
      out[p.filename().string()].push_back(label + rel);
    }
  return out;
}

std::string lookup(const FileIndex& index, const std::string& include) {
  std::string name = without_dots(include), best;
  auto it = index.find(fs::path(name).filename().string());
  if (it == index.end()) return {};
  for (const auto& p : it->second) {
    if (!same_or_below(p, name)) continue;
    // Prefer the project's own copy over a bundled one, then the shorter path.
    auto rank = [](const std::string& s) { return std::pair(third_party(s), s.size()); };
    if (best.empty() || rank(p) < rank(best)) best = p;
  }
  return best;
}

std::set<fs::path> prefix_dirs(const Workspace& ws, const CompileCommands& commands) {
  std::set<fs::path> out;
  for (const auto& c : commands)
    for (const auto& d : include_dirs(c))
      if (is_inside(d, ws.prefix())) out.insert(d.lexically_normal());
  return out;
}

}  // namespace

bool private_header(const fs::path& p) {
  return any_part(p, {"detail", "details", "_detail", "impl", "_impl", "internal", "internals", "_internal",
                      "private", "priv", "experimental", "deprecated"});
}

bool third_party(const fs::path& p) {
  return any_part(p, {"_deps", "third_party", "thirdparty", "third-party", "3rdparty", "3rd_party", "3rd-party",
                      "external", "externals", "extern", "deps", "vendor", "vendored", "submodules", "test",
                      "tests", "testing", "example", "examples", "benchmark", "benchmarks"});
}

std::vector<IncludeLine> include_lines(std::string_view text) {
  std::vector<IncludeLine> out;
  bool comment = false;
  int number = 0;
  for (const auto& line : split_lines(text)) {
    ++number;
    // Remove block comments. Strings do not matter, an #include line has none.
    std::string s;
    for (size_t i = 0; i < line.size(); ++i) {
      if (comment) {
        if (line.compare(i, 2, "*/") == 0) comment = false, ++i;
      } else if (line.compare(i, 2, "/*") == 0) {
        comment = true;
        ++i;
      } else if (line.compare(i, 2, "//") == 0 && !contains(s, "<") && !contains(s, "\"")) {
        break;
      } else {
        s += line[i];
      }
    }
    s = trim(s);
    if (s.empty() || s[0] != '#') continue;
    s = trim(std::string_view(s).substr(1));
    if (!s.starts_with("include")) continue;
    s = trim(std::string_view(s).substr(7));
    if (s.empty() || (s[0] != '"' && s[0] != '<')) continue;
    size_t end = s.find(s[0] == '"' ? '"' : '>', 1);
    if (end != s.npos && end > 1) out.push_back({s.substr(1, end - 1), s[0] == '"', number});
  }
  return out;
}

std::vector<std::string> compile_flags(const std::vector<std::string>& command) {
  std::vector<std::string> out;
  for (size_t i = 0; i + 1 < command.size(); ++i) {
    if (command[i] == "-o")
      ++i;
    else if (command[i] != "-c")
      out.push_back(command[i]);
  }
  return out;
}

std::vector<fs::path> include_dirs(const std::vector<std::string>& command) {
  std::vector<fs::path> out;
  for (size_t i = 0; i < command.size(); ++i)
    for (std::string_view flag : {"-isystem", "-iquote", "-I"}) {
      if (!command[i].starts_with(flag)) continue;
      if (command[i].size() > flag.size())
        out.emplace_back(command[i].substr(flag.size()));
      else if (i + 1 < command.size())
        out.emplace_back(command[++i]);
      break;
    }
  return out;
}

void check_includes(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (commands.empty()) return;
  const std::set<fs::path> dirs = prefix_dirs(ws, commands);
  if (dirs.empty()) return;
  const Compiler cc{ws};
  const std::vector<fs::path> system = cc.system_dirs(commands.front());

  std::set<fs::path> all_dirs = dirs;
  for (const auto& c : commands)
    for (auto& d : include_dirs(c)) all_dirs.insert(d);

  std::set<fs::path> headers;
  for (const auto& d : dirs)
    for (const auto& p : list_files(d))
      if (header_like(p)) headers.insert(p.lexically_normal());
  report.headers_scanned = headers.size();

  struct Hole {
    fs::path header;
    IncludeLine include;
  };
  std::vector<Hole> holes;
  std::map<fs::path, std::vector<fs::path>> included_by;
  for (const auto& h : headers) {
    for (const auto& inc : include_lines(read_file(h))) {
      fs::path target;
      if (inc.quoted && fs::exists(h.parent_path() / inc.name))
        target = h.parent_path() / inc.name;
      else
        for (const auto& d : all_dirs)
          if (target.empty() && fs::exists(d / inc.name)) target = d / inc.name;
      if (!target.empty()) {
        included_by[target.lexically_normal()].push_back(h);
        continue;
      }
      if (std::none_of(system.begin(), system.end(), [&](const fs::path& d) { return fs::exists(d / inc.name); }))
        holes.push_back({h, inc});
    }
  }
  if (holes.empty()) return;

  std::vector<std::pair<fs::path, std::string>> roots;
  if (ws.own_prefix()) roots = {{ws.source_now(), "<source>/"}, {ws.build_now(), "<build>/"}};
  // Folders the author's own build searched. They show what <name.h> meant.
  std::set<fs::path> author_dirs;
  if (ws.own_prefix())
    for (const auto& c : read_compile_commands(ws.build_now() / "compile_commands.json"))
      for (const auto& d : include_dirs(c)) {
        if (is_inside(d, ws.build())) author_dirs.insert(ws.build_now() / d.lexically_relative(ws.build()));
        if (is_inside(d, ws.source())) author_dirs.insert(ws.source_now() / d.lexically_relative(ws.source()));
      }
  const FileIndex author = index_files(roots);
  const FileIndex installed = index_files({{ws.prefix(), "<prefix>/"}});

  auto relative = [&](const fs::path& h) {
    fs::path best = h;
    for (const auto& d : dirs)
      if (is_inside(h, d)) best = std::min(best, h.lexically_relative(d), [](auto& a, auto& b) {
          return a.native().size() < b.native().size();
        });
    return best;
  };

  // What the compiler says about including one header, for every target. The
  // header counts as broken only if no target makes it work.
  std::map<fs::path, MissingFile> cache;
  auto ask = [&](const fs::path& h) -> const MissingFile& {
    auto [it, fresh] = cache.try_emplace(h);
    if (!fresh) return it->second;
    size_t tried = 0;
    for (const auto& c : commands) {
      if (++tried > kMaxCommands) break;
      auto r = cc.preprocess(c, h);
      if (r.ok()) {
        it->second = {};
        break;
      }
      if (it->second.name.empty()) it->second = missing_file(r.output);
    }
    return it->second;
  };

  std::map<std::string, std::set<std::string>> external;  // missing file, headers
  for (const auto& hole : holes) {
    std::string have = lookup(author, hole.include.name), elsewhere = lookup(installed, hole.include.name);
    // <uv.h> can be the project's uv.h or somebody else's. It counts as the
    // project's only if the author's build would have found it.
    if (!hole.include.quoted && !contains(hole.include.name, "/") &&
        std::none_of(author_dirs.begin(), author_dirs.end(),
                     [&](const fs::path& d) { return fs::exists(d / hole.include.name); })) {
      have.clear();
      elsewhere.clear();
    }

    // Headers that lead to this line, nearest first. Public ones come first.
    std::vector<fs::path> open, closed;
    std::deque<fs::path> queue{hole.header};
    std::set<fs::path> seen{hole.header};
    while (!queue.empty() && open.size() < kMaxEntries) {
      fs::path h = queue.front();
      queue.pop_front();
      if (main_header(h) || h.extension().empty()) (private_header(relative(h)) ? closed : open).push_back(h);
      for (const auto& up : included_by[h])
        if (seen.insert(up).second) queue.push_back(up);
    }
    if (closed.size() > kMaxEntries) closed.resize(kMaxEntries);
    size_t open_count = open.size();
    open.insert(open.end(), closed.begin(), closed.end());

    for (size_t i = 0; i < open.size(); ++i) {
      const MissingFile& m = ask(open[i]);
      if (m.name != hole.include.name || m.from != hole.header) continue;
      std::string entry = relative(open[i]).generic_string();
      if (have.empty() && elsewhere.empty()) {
        external[hole.include.name].insert(entry);
        break;
      }
      Finding f;
      f.level = Level::Error;
      f.kind = "missing-header";
      f.subject = "#include <" + entry + ">";
      std::string where = "<prefix>/" + hole.header.lexically_relative(ws.prefix()).generic_string() + ":" +
                          std::to_string(hole.include.line);
      if (!elsewhere.empty()) {
        f.message = where + " asks for \"" + hole.include.name + "\". The file is installed as " + elsewhere +
                    ", and that path does not match.";
        if (!ws.own_prefix()) {
          // A shared prefix such as /usr holds many files with common names.
          f.level = Level::Note;
          f.message += " It may be a different file with the same name.";
        }
      } else {
        f.message = where + " asks for \"" + hole.include.name + "\". It exists as " + have + " but was not installed.";
        if (third_party(have)) {
          f.level = Level::Note;
          f.message += " It belongs to a dependency, so consumers have to bring their own.";
        }
      }
      if (i >= open_count) {
        f.level = Level::Note;
        f.message += " Only headers in private, experimental or deprecated folders reach it.";
      }
      f.evidence.push_back(ws.pretty(m.line));
      report.add(std::move(f));
      break;
    }
  }

  for (const auto& [name, users] : external) {
    Finding f{Level::Unchecked, "external-header", name, "", {}};
    f.message = std::to_string(users.size()) + (users.size() == 1 ? " header needs" : " headers need") +
                " this file, and the compiler does not find it here: " + *users.begin() + (users.size() > 1 ? ", ..." : "");
    report.add(std::move(f));
  }
}

void check_headers_alone(const Workspace& ws, const CompileCommands& commands, Report& report) {
  const Compiler cc{ws};
  std::set<fs::path> done;
  for (const auto& d : prefix_dirs(ws, commands))
    for (const auto& h : list_files(d)) {
      fs::path rel = h.lexically_relative(d);
      if (!main_header(h) || private_header(rel) || !done.insert(h).second) continue;
      std::string output;
      bool ok = false;
      size_t tried = 0;
      for (const auto& c : commands) {
        if (ok || ++tried > kMaxCommands) break;
        for (const char* lang : {"c++", "c"}) {
          // A C compile with C++ flags is noise, so C is only a second chance.
          auto r = cc.compile(c, h, lang);
          if (r.ok()) {
            ok = true;
            break;
          }
          if (output.empty()) output = r.output;
        }
      }
      if (ok || interrupted()) continue;
      std::string error = first_error(output);
      Finding f{Level::Error, "header-not-standalone", "#include <" + rel.generic_string() + ">",
                "does not compile as the only #include in a file.", {ws.pretty(error)}};
      if (contains(error, "#error")) {
        f.level = Level::Unchecked;
        f.message = "stops with its own #error when included directly.";
      } else if (!missing_file(output).name.empty()) {
        continue;  // check_includes has already dealt with it
      }
      report.add(std::move(f));
    }
}
