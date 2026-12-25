// SPDX-License-Identifier: GPL-3.0-or-later
#include "includes.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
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
    std::string s = lower(part.generic_string());
    if (std::find(names.begin(), names.end(), s) != names.end()) return true;
  }
  return false;
}

bool main_header(const fs::path& p) {
  std::string e = lower(p.extension().generic_string());
  return e == ".h" || e == ".hh" || e == ".hpp" || e == ".hxx" || e == ".h++";
}

bool header_like(const fs::path& p) {
  std::string e = lower(p.extension().generic_string());
  return main_header(p) || e == ".inl" || e == ".ipp" || e == ".tpp" || e == ".tcc" || e == ".txx" ||
         e == ".inc" || e == ".def" || e.empty();
}

// foo_p.h and foo_internal.h are common names for private headers.
bool private_name(const fs::path& p) {
  const std::string s = lower(p.stem().generic_string());
  return s.ends_with("_p") || contains(s, "private") || contains(s, "internal") || s.ends_with("_intern") || s.ends_with("_impl") || s.ends_with("-impl");
}

struct Compiler {
  const Workspace& ws;

  RunResult preprocess(const std::vector<std::string>& command, const fs::path& header) const {
    auto args = command;
    args.insert(args.end(), {"-w", "-E", "-o", kNullDevice, "-x", "c++", header.generic_string()});
    return run(args, ws.root(), kCompileTimeout);
  }

  RunResult compile(const std::vector<std::string>& command, const fs::path& header, const char* lang) const {
    auto args = command;
    args.insert(args.end(), {"-w", "-fsyntax-only", "-include", header.generic_string(), "-x", lang, kNullDevice});
    return run(args, ws.root(), kCompileTimeout);
  }

  std::vector<fs::path> system_dirs(const std::vector<std::string>& command) const {
    auto args = command;
    args.insert(args.end(), {"-E", "-v", "-o", kNullDevice, "-x", "c++", kNullDevice});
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
  int number = 0;    // and the line in it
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
    // The first colon can belong to a drive letter.
    size_t colon = l.find(':', l.size() > 2 && l[1] == ':' ? 2 : 0);
    fs::path from = fs::path(l.substr(0, colon)).lexically_normal();
    const int number = colon == l.npos ? 0 : std::atoi(l.c_str() + colon + 1);
    if (size_t end = rest.find(": No such file"); end != rest.npos) return {rest.substr(0, end), l, from, number};
    if (size_t end = rest.find("' file not found"); end != rest.npos && rest[0] == '\'')
      return {rest.substr(1, end - 1), l, from, number};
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
      out[p.filename().generic_string()].push_back(label + rel);
    }
  return out;
}

std::string lookup(const FileIndex& index, const std::string& include) {
  std::string name = without_dots(include), best;
  auto it = index.find(fs::path(name).filename().generic_string());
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

// Which installed header includes which.
struct HeaderGraph {
  struct Hole {
    fs::path header;
    IncludeLine include;
  };
  std::set<fs::path> headers;
  std::map<fs::path, std::vector<fs::path>> includes, included_by;
  std::vector<Hole> holes;  // includes that no folder of the consumer resolves
};

HeaderGraph read_graph(const Workspace& ws, const CompileCommands& commands) {
  HeaderGraph g;
  std::set<fs::path> all_dirs;
  for (const auto& c : commands)
    for (auto& d : include_dirs(c)) all_dirs.insert(d);
  for (const auto& d : prefix_dirs(ws, commands))
    for (const auto& p : list_files(d))
      if (header_like(p)) g.headers.insert(p.lexically_normal());
  for (const auto& h : g.headers)
    for (const auto& inc : include_lines(read_file(h))) {
      fs::path target;
      if (inc.quoted && fs::exists(h.parent_path() / inc.name)) target = h.parent_path() / inc.name;
      for (const auto& d : all_dirs)
        if (target.empty() && fs::exists(d / inc.name)) target = d / inc.name;
      if (target.empty()) {
        g.holes.push_back({h, inc});
      } else {
        g.included_by[target.lexically_normal()].push_back(h);
        g.includes[h].push_back(target.lexically_normal());
      }
    }
  return g;
}

fs::path shortest_name(const fs::path& header, const std::set<fs::path>& dirs) {
  fs::path best = header;
  for (const auto& d : dirs)
    if (is_inside(header, d)) {
      fs::path rel = header.lexically_relative(d);
      if (rel.native().size() < best.native().size()) best = rel;
    }
  return best;
}

}  // namespace

bool private_header(const fs::path& p) {
  return private_name(p) || any_part(p, {"detail", "details", "_detail", "impl", "_impl", "internal", "internals", "_internal",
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

bool gcc_style(const std::vector<std::string>& command) {
  return !command.empty() && !lower(fs::path(command[0]).stem().string()).ends_with("cl");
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

  const HeaderGraph graph = read_graph(ws, commands);
  report.headers_scanned = graph.headers.size();
  const auto& included_by = graph.included_by;
  std::vector<HeaderGraph::Hole> holes;
  for (const auto& hole : graph.holes)
    if (std::none_of(system.begin(), system.end(), [&](const fs::path& d) { return fs::exists(d / hole.include.name); }))
      holes.push_back(hole);
  if (holes.empty()) return;

  std::vector<std::pair<fs::path, std::string>> roots;
  if (ws.own_prefix()) roots = {{ws.source_now(), "<source>/"}, {ws.build_now(), "<build>/"}};
  // Folders the author's own build searched. They show what <name.h> meant.
  std::set<fs::path> author_dirs;
  if (ws.own_prefix())
    for (const auto& c : read_compile_commands(ws.build_now() / "compile_commands.json", ws.build()))
      for (const auto& d : include_dirs(c)) {
        if (is_inside(d, ws.build())) author_dirs.insert(ws.build_now() / d.lexically_relative(ws.build()));
        if (is_inside(d, ws.source())) author_dirs.insert(ws.source_now() / d.lexically_relative(ws.source()));
      }
  const FileIndex author = index_files(roots);
  const FileIndex installed = index_files({{ws.prefix(), "<prefix>/"}});

  auto relative = [&](const fs::path& h) { return shortest_name(h, dirs); };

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
      if (auto up = included_by.find(h); up != included_by.end())
        for (const auto& u : up->second)
          if (seen.insert(u).second) queue.push_back(u);
    }
    if (closed.size() > kMaxEntries) closed.resize(kMaxEntries);
    size_t open_count = open.size();
    open.insert(open.end(), closed.begin(), closed.end());

    for (size_t i = 0; i < open.size(); ++i) {
      const MissingFile& m = ask(open[i]);
      if (m.name != hole.include.name || m.from != hole.header || m.number != hole.include.line) continue;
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
        f.message += " Only private, experimental or deprecated headers reach it.";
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

namespace {

// The -std and -D flags of the author's own C++ files, most common set first.
std::vector<std::vector<std::string>> author_flags(const Workspace& ws) {
  std::map<std::vector<std::string>, int> sets;
  for (const auto& c : read_compile_commands(ws.build_now() / "compile_commands.json", ws.build())) {
    if (c.empty() || lower(fs::path(c.back()).extension().generic_string()) == ".c") continue;
    std::set<std::string> flags;
    for (size_t i = 0; i < c.size(); ++i) {
      if (c[i].starts_with("-std=") || (c[i].starts_with("-D") && c[i].size() > 2)) flags.insert(c[i]);
      if (c[i] == "-D" && i + 1 < c.size()) flags.insert("-D" + c[i + 1]);
    }
    ++sets[{flags.begin(), flags.end()}];
  }
  std::vector<std::pair<int, std::vector<std::string>>> order;
  for (const auto& [flags, n] : sets) order.emplace_back(-n, flags);
  std::sort(order.begin(), order.end());
  std::vector<std::vector<std::string>> out;
  for (auto& [n, flags] : order)
    if (!flags.empty() && out.size() < 4) out.push_back(flags);
  return out;
}

}  // namespace

void check_author_flags(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (!ws.own_prefix() || commands.empty()) return;
  constexpr size_t kMaxHeaders = 25;
  const auto dirs = prefix_dirs(ws, commands);
  const HeaderGraph graph = read_graph(ws, commands);
  const Compiler cc{ws};

  // The headers users start from: public, and no other header includes them.
  // Those that pull in the most come first.
  std::vector<std::pair<size_t, fs::path>> starts;
  for (const auto& h : graph.headers) {
    if (!main_header(h) || graph.included_by.count(h) || private_header(shortest_name(h, dirs))) continue;
    std::set<fs::path> seen{h};
    std::deque<fs::path> queue{h};
    while (!queue.empty()) {
      auto next = graph.includes.find(queue.front());
      queue.pop_front();
      if (next == graph.includes.end()) continue;
      for (const auto& n : next->second)
        if (seen.insert(n).second) queue.push_back(n);
    }
    starts.emplace_back(seen.size(), h);
  }
  std::stable_sort(starts.begin(), starts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  if (starts.size() > kMaxHeaders) starts.resize(kMaxHeaders);

  auto sets = author_flags(ws);
  const bool have_flags = !sets.empty();
  if (!have_flags) sets = {{"-std=c++20"}, {"-std=c++23"}};  // header-only, the author compiled nothing

  std::map<std::string, std::vector<std::string>> needs;  // flags, headers
  std::map<std::string, std::string> error_of;
  for (const auto& [size, h] : starts) {
    if (interrupted()) return;
    std::string error;
    bool ok = false;
    for (size_t i = 0; i < commands.size() && i < kMaxCommands && !ok; ++i) {
      auto r = cc.compile(commands[i], h, "c++");
      ok = r.ok();
      if (error.empty()) error = first_error(r.output);
    }
    if (ok) continue;
    auto works = [&](const std::vector<std::string>& extra) {
      auto c = commands.front();
      c.insert(c.end(), extra.begin(), extra.end());
      return cc.compile(c, h, "c++").ok();
    };
    for (const auto& set : sets) {
      if (!works(set)) continue;
      // Name the flags that matter.
      std::vector<std::string> keep = set;
      for (const auto& f : set) {
        auto fewer = keep;
        fewer.erase(std::find(fewer.begin(), fewer.end(), f));
        if (works(fewer)) keep = fewer;
      }
      needs[join(keep, " ")].push_back(shortest_name(h, dirs).generic_string());
      error_of.try_emplace(join(keep, " "), error);
      break;
    }
  }
  for (const auto& [flags, headers] : needs) {
    Finding f{Level::Error, "needs-author-flags", "#include <" + headers.front() + ">", "", {ws.pretty(error_of[flags])}};
    f.message = "compiles with " + flags + ", which " +
                (have_flags ? "the author's build uses. No target passes it on to consumers."
                            : "no target asks for. A consumer with the compiler's default does not get it.");
    if (headers.size() > 1) f.message += " The same goes for " + std::to_string(headers.size() - 1) + " more.";
    // Consumers often choose a standard themselves, but not a macro.
    if (!contains(flags, "-D")) f.level = Level::Note;
    report.add(std::move(f));
  }
}

namespace {

// True if most headers next to this one were installed and no CMake file names
// it. An option that is off would name the header or its folder.
bool looks_forgotten(const Workspace& ws, const fs::path& header, const std::set<fs::path>& dirs) {
  const fs::path folder = (ws.source_now() / header).parent_path();
  size_t found = 0, missing = 0;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(folder, ec)) {
    if (!main_header(e.path())) continue;
    const std::string path = e.path().lexically_relative(ws.source_now()).generic_string();
    bool same = false;
    for (const auto& d : dirs)
      for (fs::path tail = path; !same && !tail.empty();) {
        same = fs::exists(d / tail);
        const std::string t = tail.generic_string();
        const size_t slash = t.find('/');
        tail = slash == t.npos ? "" : t.substr(slash + 1);
      }
    ++(same ? found : missing);
  }
  if (!found || missing > found) return false;
  for (const auto& p : list_files(ws.source_now()))
    if ((p.extension() == ".cmake" || p.filename() == "CMakeLists.txt") &&
        contains(read_file(p), header.filename().generic_string()))
      return false;
  return true;
}

}  // namespace

void check_documented_headers(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (!ws.own_prefix() || commands.empty()) return;
  const auto dirs = prefix_dirs(ws, commands);
  const auto system = Compiler{ws}.system_dirs(commands.front());
  auto found = [&](const std::string& name) {
    auto in = [&](const fs::path& d) { return fs::exists(d / name); };
    return std::any_of(dirs.begin(), dirs.end(), in) || std::any_of(system.begin(), system.end(), in);
  };

  // What the README and the examples tell users to include.
  std::map<std::string, std::string> wanted;  // header, first place that asks for it
  std::map<std::string, std::vector<fs::path>> sources;  // file name, headers in the source
  for (const auto& p : list_files(ws.source_now())) {
    const fs::path rel = p.lexically_relative(ws.source_now());
    if (rel.generic_string().starts_with(".git/")) continue;
    if (main_header(p) && !third_party(rel) && !private_header(rel)) sources[p.filename().string()].push_back(rel);
    const std::string ext = lower(p.extension().string());
    const bool readme = rel.parent_path().empty() && lower(rel.generic_string()).starts_with("readme");
    const bool example = any_part(rel.parent_path(), {"example", "examples", "sample", "samples", "tutorial"}) &&
                         (ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx");
    if (!readme && !example) continue;
    if (example && any_part(rel, {"_deps", "third_party", "thirdparty", "external", "extern", "vendor", "deps"})) continue;
    for (const auto& inc : include_lines(read_file(p))) {
      auto [it, fresh] = wanted.try_emplace(inc.name, rel.generic_string());
      if (!fresh && readme) it->second = rel.generic_string();
    }
  }
  for (const auto& [name, place] : wanted) {
    if (contains(name, "..") || found(name)) continue;
    for (const auto& rel : sources[fs::path(name).filename().string()]) {
      const std::string path = rel.generic_string();
      if (!same_or_below(path, name)) continue;
      // It has to come from a folder whose other headers were installed under
      // the same names. Otherwise it was never meant for users.
      const fs::path from = ws.source_now() / path.substr(0, path.size() - name.size());
      size_t siblings = 0;
      for (const auto& d : dirs)
        for (const auto& p : list_files(d)) siblings += main_header(p) && fs::exists(from / p.lexically_relative(d));
      if (!siblings) continue;
      // The header may belong to an option that is off, and examples can use
      // private headers. Then this is only a note.
      const bool forgotten = lower(place).starts_with("readme") && looks_forgotten(ws, rel, dirs);
      report.add({forgotten ? Level::Error : Level::Note, "documented-header", "#include <" + name + ">",
                  "is what <source>/" + place + " tells users to write. The file exists as <source>/" + path +
                      " but was not installed, unlike others from the same folder." +
                      (forgotten ? " No CMake file mentions it." : ""),
                  {}});
      break;
    }
  }
}

std::string plain_name(const std::string& symbol) {
  if (contains(symbol, " for ")) return symbol;  // "vtable for Foo" is not something users write
  std::string name;
  int depth = 0;
  for (char c : symbol) {
    if (c == '(' && depth == 0) break;
    if (c == '<') ++depth;
    if (depth == 0) name += c;
    if (c == '>' && depth > 0) --depth;
  }
  // MSVC and templates put the return type in front.
  if (size_t at = name.find_last_of(": *&"); at != name.npos) name.erase(0, at + 1);
  return name;
}

bool named_in_headers(const Workspace& ws, const std::string& symbol) {
  const std::string name = plain_name(symbol);
  if (name.empty()) return false;
  auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
  for (const auto& p : list_files(ws.prefix())) {
    if (!main_header(p)) continue;
    const std::string text = read_file(p);
    for (size_t at = 0; (at = text.find(name, at)) != text.npos; at += name.size())
      if ((at == 0 || !word(text[at - 1])) && (at + name.size() == text.size() || !word(text[at + name.size()]))) return true;
  }
  return false;
}

bool check_no_headers(const Workspace& ws, Report& report) {
  if (!ws.own_prefix()) return false;
  for (const auto& p : list_files(ws.prefix()))
    if (header_like(p) && (main_header(p) || is_inside(p, ws.prefix() / "include"))) return false;
  std::vector<std::string> have;
  for (const auto& p : list_files(ws.source_now())) {
    fs::path rel = p.lexically_relative(ws.source_now());
    if (main_header(p) && !third_party(rel) && !private_header(rel) && any_part(rel.parent_path(), {"include", "inc"}))
      have.push_back("<source>/" + rel.generic_string());
  }
  if (have.empty()) return false;
  const size_t count = have.size();
  if (count > 5) have.resize(5);
  report.add({Level::Error, "no-headers", "installed files",
              "contain no header at all, but the source has " + std::to_string(count) + " in a public folder.", have});
  return true;
}

void check_left_behind(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (!ws.own_prefix()) return;
  std::map<std::string, std::vector<std::string>> installed;  // file name, paths below an include folder
  for (const auto& d : prefix_dirs(ws, commands))
    for (const auto& p : list_files(d))
      installed[p.filename().generic_string()].push_back(p.lexically_relative(d).generic_string());

  std::map<fs::path, std::vector<fs::path>> folders;
  for (const auto& p : list_files(ws.source_now())) {
    fs::path rel = p.lexically_relative(ws.source_now());
    if (main_header(p) && !third_party(rel) && !private_header(rel)) folders[rel.parent_path()].push_back(rel);
  }

  // Source files of the author's build that include a header of their own name.
  std::map<std::string, std::vector<std::string>> compiled;  // stem, included names
  for (const auto& c : read_compile_commands(ws.build_now() / "compile_commands.json", ws.build())) {
    if (c.empty() || !is_inside(c.back(), ws.source())) continue;
    const fs::path file = ws.source_now() / fs::path(c.back()).lexically_relative(ws.source());
    auto [it, fresh] = compiled.try_emplace(file.stem().generic_string());
    for (const auto& inc : include_lines(read_file(file)))
      if (fs::path(inc.name).stem() == file.stem()) it->second.push_back(without_dots(inc.name));
  }
  auto has_source = [&](const fs::path& header) {
    auto it = compiled.find(header.stem().generic_string());
    return it != compiled.end() && std::any_of(it->second.begin(), it->second.end(), [&](const std::string& name) {
             return same_or_below(header.generic_string(), name);
           });
  };

  for (const auto& [folder, files] : folders) {
    std::vector<std::string> missing, built;
    size_t found = 0;
    for (const auto& f : files) {
      auto it = installed.find(f.filename().generic_string());
      bool same = false;
      if (it != installed.end())
        for (const auto& path : it->second) same = same || same_or_below(f.generic_string(), path);
      if (same) {
        ++found;
      } else {
        missing.push_back(f.filename().generic_string());
        if (has_source(f)) built.push_back(missing.back());
      }
    }
    if (missing.empty() || !found) continue;
    const auto names = [](const std::vector<std::string>& v) { return join(v, ", ") + (v.size() == 1 ? " was not" : " were not"); };
    const std::string subject = "<source>/" + folder.generic_string();
    const std::string count = std::to_string(found) + (found == 1 ? " header" : " headers") + " of this folder " +
                              (found == 1 ? "was" : "were") + " installed and ";
    // One or two missing among many installed ones look like an oversight.
    if (found >= 4 && missing.size() * 4 <= found)
      report.add({Level::Note, "left-behind", subject, count + names(missing) + ".", {}});
    // So does a header whose source file is in the library. If most of the
    // folder is missing, it holds private headers too.
    else if (!built.empty() && missing.size() <= found)
      report.add({Level::Note, "left-behind", subject,
                  count + names(built) + ", but the source file of the same name was compiled.", {}});
  }
}
