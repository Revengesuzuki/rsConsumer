// SPDX-License-Identifier: GPL-3.0-or-later
#include "includes.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>

#include "commands.h"

namespace {

constexpr size_t kMaxEntries = 6;   // headers tried for one missing file
constexpr size_t kMaxCommands = 6;  // targets tried for one header

// MSVC does not always keep the case of a path, and not every letter. a is the
// path in its message.
bool same_file(const fs::path& a, const fs::path& b) {
  const std::string x = lower(a.generic_string()), y = lower(b.generic_string());
  return a == b || x == y || same_except_letters(x, y);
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
  // Consumers compile these too, wherever they are.
  if (ws.own_prefix())
    for (const auto& p : list_files(ws.prefix()))
      if (module_file(p)) g.headers.insert(p.lexically_normal());
  for (const auto& h : g.headers)
    for (const auto& inc : include_lines(read_file(h))) {
      fs::path target;
      if (inc.quoted && is_file(h.parent_path() / inc.name)) target = h.parent_path() / inc.name;
      for (const auto& d : all_dirs)
        if (target.empty() && is_file(d / inc.name)) target = d / inc.name;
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

void check_includes(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (commands.empty()) return;
  const std::set<fs::path> dirs = prefix_dirs(ws, commands);
  const Compiler cc{ws};
  const std::vector<fs::path> system = cc.system_dirs(commands.front());

  const HeaderGraph graph = read_graph(ws, commands);
  report.headers_scanned = graph.headers.size();
  const auto& included_by = graph.included_by;
  std::vector<HeaderGraph::Hole> holes;
  for (const auto& hole : graph.holes)
    if (std::none_of(system.begin(), system.end(), [&](const fs::path& d) { return is_file(d / hole.include.name); }))
      holes.push_back(hole);
  if (holes.empty()) return;

  std::vector<std::pair<fs::path, std::string>> roots;
  if (ws.own_prefix()) roots = {{ws.source_now(), "<source>/"}, {ws.build_now(), "<build>/"}};
  const std::set<fs::path> author_dirs = author_include_dirs(ws);  // they show what <name.h> meant
  const FileIndex author = index_files(roots);
  const FileIndex installed = index_files({{ws.prefix(), "<prefix>/"}});

  auto relative = [&](const fs::path& h) {
    return module_file(h) ? "<prefix>" / h.lexically_relative(ws.prefix()) : shortest_name(h, dirs);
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
    // Of several files with that name, show the one the author's build used.
    if (!have.empty())
      for (const auto& d : author_dirs)
        for (const auto& [root, label] : roots)
          if (const fs::path p = (d / hole.include.name).lexically_normal(); is_inside(p, root) && is_file(p))
            if (const std::string used = label + p.lexically_relative(root).generic_string(); third_party(used) == third_party(have)) have = used;
    // <uv.h> can be the project's uv.h or somebody else's. It counts as the
    // project's only if the author's build would have found it.
    if (!hole.include.quoted && !contains(hole.include.name, "/") &&
        std::none_of(author_dirs.begin(), author_dirs.end(),
                     [&](const fs::path& d) { return is_file(d / hole.include.name); })) {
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
      if (main_header(h) || module_file(h) || h.extension().empty()) (private_header(relative(h)) ? closed : open).push_back(h);
      if (auto up = included_by.find(h); up != included_by.end())
        for (const auto& u : up->second)
          if (seen.insert(u).second) queue.push_back(u);
    }
    if (closed.size() > kMaxEntries) closed.resize(kMaxEntries);
    size_t open_count = open.size();
    open.insert(open.end(), closed.begin(), closed.end());

    for (size_t i = 0; i < open.size(); ++i) {
      const MissingFile& m = ask(open[i]);
      if (!same_except_letters(m.name, hole.include.name) || !same_file(m.from, hole.header) || m.number != hole.include.line) continue;
      std::string entry = relative(open[i]).generic_string();
      if (have.empty() && elsewhere.empty()) {
        external[hole.include.name].insert(entry);
        break;
      }
      Finding f;
      f.level = Level::Error;
      f.kind = "missing-header";
      f.subject = module_file(open[i]) ? entry : "#include <" + entry + ">";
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
      if (stops_itself(output)) {
        f.level = Level::Unchecked;
        f.message = "stops with its own #error when included directly.";
      } else if (!missing_file(output).name.empty()) {
        continue;  // check_includes has already dealt with it
      }
      report.add(std::move(f));
    }
}

namespace {

// The -std and -D flags of the author's own files, most common set first. The
// headers are compiled as C++, so C files give only their macros.
std::vector<std::vector<std::string>> author_flags(const Workspace& ws) {
  std::map<std::vector<std::string>, int> sets;
  for (const auto& c : build_commands(ws.build_now(), ws.build(), ws.config())) {
    if (c.empty()) continue;
    const bool c_file = lower(fs::path(c.back()).extension().generic_string()) == ".c";
    std::set<std::string> flags;
    const bool msvc = msvc_style(c);
    for (size_t i = 0; i < c.size(); ++i) {
      if ((c[i].starts_with("-std=") && !c_file) || (c[i].starts_with("-D") && c[i].size() > 2)) flags.insert(c[i]);
      if (c[i] == "-D" && i + 1 < c.size()) flags.insert("-D" + c[i + 1]);
      if (msvc && c[i].starts_with("/D") && c[i].size() > 2) flags.insert("-D" + c[i].substr(2));
      if (msvc && !c_file && c[i].size() > 1 && (c[i][0] == '/' || c[i][0] == '-'))
        for (std::string_view name : {"std:", "Zc:", "permissive-", "utf-8"})
          if (std::string_view(c[i]).substr(1).starts_with(name)) flags.insert("/" + c[i].substr(1));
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
  if (!have_flags && msvc_style(commands.front()))  // header-only, the author compiled nothing
    sets = {{"/std:c++20"}, {"/std:c++latest"}};
  else if (!have_flags)
    sets = {{"-std=c++20"}, {"-std=c++23"}};

  std::map<std::string, std::vector<std::string>> needs;  // flags, headers
  std::map<std::string, std::string> error_of;
  // Some headers say themselves that only the library may include them. If the
  // message names the macro, it asks the user for it.
  std::set<std::string> refused;
  for (const auto& [size, h] : starts) {
    if (interrupted()) return;
    std::string error;
    bool ok = false, own_error = false;
    for (size_t i = 0; i < commands.size() && i < kMaxCommands && !ok; ++i) {
      auto r = cc.compile(commands[i], h, "c++");
      ok = r.ok();
      if (!error.empty() || ok) continue;
      error = first_error(r.output);
      own_error = stops_itself(r.output);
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
      if (own_error && contains(join(keep, " "), "-D") && std::none_of(keep.begin(), keep.end(), [&](const std::string& f) {
            return f.starts_with("-D") && contains(error, f.substr(2, f.find('=') - 2));
          }))
        refused.insert(join(keep, " "));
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
    if (refused.count(flags)) {
      f.level = Level::Note;
      f.message = "stops with its own #error for everybody who does not set " + flags + ". It may not be meant for users.";
    }
    report.add(std::move(f));
  }
}

namespace {

// Where the sign of an operator such as operator<< starts, or npos. Those with
// a word instead, such as operator bool, count as ordinary names.
size_t operator_sign(const std::string& name) {
  const size_t at = name.find("operator");
  if (at == name.npos || (at > 0 && name_char(name[at - 1])) || at + 8 >= name.size()) return name.npos;
  return contains("+-*/%^&|~!=<>,[(", name.substr(at + 8, 1)) ? at + 8 : name.npos;
}

// "int a::b<int>::foo<int>(int)" is a::b::foo.
std::string qualified_name(const std::string& symbol) {
  std::string name = symbol, sign;
  if (const size_t at = operator_sign(symbol); at != symbol.npos) {
    const size_t end = symbol.compare(at, 2, "()") == 0 ? at + 2 : symbol.find_first_of(" (", at);
    sign = symbol.substr(at, end - at);
    name = symbol.substr(0, at);
  }
  std::string out;
  int depth = 0;
  for (char c : name) {
    if (c == '(' && depth == 0) break;
    if (c == '<') ++depth;
    if (depth == 0) out += c;
    if (c == '>' && depth > 0) --depth;
  }
  if (const size_t tag = out.find("[abi:"); tag != out.npos) out.erase(tag);  // GCC, for std::string as the result
  // MSVC and templates put the return type in front.
  if (const size_t at = out.find_last_of(" *&"); at != out.npos) out.erase(0, at + 1);
  return out + sign;
}

// operator << (, with or without the spaces.
bool declares_operator(const std::string& text, const std::string& sign) {
  for (size_t at = 0; (at = text.find("operator", at)) != text.npos;) {
    at = text.find_first_not_of(" \t\n", at + 8);
    if (at == text.npos || text.compare(at, sign.size(), sign) != 0) continue;
    const size_t next = text.find_first_not_of(" \t\n", at + sign.size());
    if (next != text.npos && text[next] == '(') return true;
  }
  return false;
}

}  // namespace

std::string plain_name(const std::string& symbol) {
  if (contains(symbol, " for ")) return symbol;  // "vtable for Foo" is not something users write
  std::string name = qualified_name(symbol);
  if (const size_t at = operator_sign(name); at != name.npos) return name.substr(at - 8);
  if (size_t at = name.rfind(':'); at != name.npos) name.erase(0, at + 1);
  return name;
}

std::string outer_scope(const std::string& symbol) {
  const std::string name = qualified_name(symbol);
  const size_t end = name.find("::");
  return end == name.npos || contains(symbol, " for ") ? std::string() : name.substr(0, end);
}

bool named_in_headers(const Workspace& ws, const CompileCommands& commands, const std::string& symbol) {
  const std::string name = plain_name(symbol), scope = outer_scope(symbol);
  if (name.empty()) return false;
  const size_t sign = operator_sign(name);
  // Another library can have a function of the same name. Then the headers do
  // not mention its namespace.
  bool declared = false, scoped = scope.empty();
  for (const auto& c : commands)  // namespace TOY_NAMESPACE, with -DTOY_NAMESPACE=toy
    for (const auto& a : c) scoped = scoped || ((a.starts_with("-D") || a.starts_with("/D")) && has_word(a, scope));
  for (const auto& p : list_files(ws.prefix())) {
    if (!main_header(p)) continue;
    const std::string text = read_file(p);
    declared = declared || (sign == name.npos ? has_word(text, name) : declares_operator(text, name.substr(sign)));
    scoped = scoped || has_word(text, scope);
    if (declared && scoped) return true;
  }
  return false;
}
