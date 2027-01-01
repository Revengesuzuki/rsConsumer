// SPDX-License-Identifier: GPL-3.0-or-later
#include "includes.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

#include "cmake_files.h"
#include "commands.h"

namespace {

constexpr size_t kMaxEntries = 6;   // headers tried for one missing file
constexpr size_t kMaxCommands = 6;  // targets tried for one header
constexpr size_t kMaxSets = 12;     // sets of the author's flags tried for one header

// One entry can stand for two arguments: "-include file".
using Flags = std::vector<std::string>;

std::vector<std::string> as_arguments(const Flags& flags) {
  std::vector<std::string> out;
  for (const auto& f : flags) {
    const bool two = f.starts_with("-include ");
    if (two) out.push_back("-include");
    out.push_back(two ? f.substr(9) : f);
  }
  return out;
}

constexpr std::string_view kOtherFlags[] = {"-fmodule", "-fdeps", "-fpch", "-fprofile", "-fPIC", "-fPIE", "-fpic", "-fpie", "-flto", "-fvisibility", "-fdiagnostics", "-fcolor"};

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

// How many parts at the end of two paths are the same.
size_t same_parts(const fs::path& a, const fs::path& b) {
  size_t n = 0;
  for (auto x = a.end(), y = b.end(); x != a.begin() && y != b.begin() && *--x == *--y;) ++n;
  return n;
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

void check_includes(const Workspace& ws, const CompileCommands& commands, const std::set<std::string>* libraries, const TargetNames& names, Report& report) {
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

  // The folder outside of the project where the library itself finds a header,
  // if a source file of the library includes the installed header that needs it.
  const auto authors = ws.own_prefix() ? author_commands(ws) : CompileCommands();
  std::set<fs::path> sources;
  auto now = [&](const fs::path& p) {
    if (is_inside(p, ws.source())) return ws.source_now() / p.lexically_relative(ws.source());
    return is_inside(p, ws.build()) ? ws.build_now() / p.lexically_relative(ws.build()) : p;
  };
  auto found_by_library = [&](const HeaderGraph::Hole& hole) -> fs::path {
    if (sources.empty() && !authors.empty()) sources = library_sources(ws, libraries);
    std::vector<fs::path> reach{hole.header};
    for (size_t i = 0; i < reach.size(); ++i)
      if (auto up = included_by.find(reach[i]); up != included_by.end())
        for (const auto& u : up->second)
          if (std::find(reach.begin(), reach.end(), u) == reach.end()) reach.push_back(u);
    for (const auto& c : authors) {
      if (c.empty() || !sources.count(fs::path(c.back()).lexically_normal())) continue;
      std::vector<fs::path> own;
      fs::path outside;
      for (const auto& d : include_dirs(c))
        if (is_inside(d, ws.root()))
          own.push_back(now(d));
        else if (outside.empty() && is_file(d / hole.include.name))
          outside = d.lexically_normal();
      if (outside.empty()) continue;
      // A folder that the user has named is not the package's to pass on.
      bool named = false;
      for (const char* flags : {"CMAKE_CXX_FLAGS", "CMAKE_C_FLAGS"}) {
        auto given = split_flags(cache_value(ws.build_now(), flags));
        given.insert(given.begin(), c.front());
        for (const auto& d : include_dirs(given)) {
          std::error_code ec;  // the same folder can have two names, for example a short one on Windows
          named = named || fs::equivalent(d, outside, ec);
        }
      }
      if (named) continue;
      std::vector<fs::path> files{now(fs::path(c.back()).lexically_normal())};
      std::set<fs::path> seen(files.begin(), files.end());
      for (size_t i = 0; i < files.size(); ++i)
        for (const auto& inc : include_lines(read_file(files[i]))) {
          if (std::any_of(reach.begin(), reach.end(), [&](const fs::path& h) { return same_or_below(h.generic_string(), without_dots(inc.name)); })) return outside;
          fs::path next = fs::path(inc.name).is_absolute() ? now(inc.name) : fs::path();  // a unity build names whole paths
          if (!is_file(next)) next = files[i].parent_path() / inc.name;
          for (const auto& d : own)
            if (!is_file(next)) next = d / inc.name;
          if (is_file(next) && seen.insert(next.lexically_normal()).second) files.push_back(next.lexically_normal());
        }
    }
    return {};
  };

  // The file that the author's compiler took for this line, if it is one of the
  // project. Two folders of the source can have a version.h each.
  auto meant = [&](const HeaderGraph::Hole& hole) -> std::string {
    auto full = [&](const std::string& p) {
      const auto& [root, label] = p.starts_with(roots[0].second) ? roots[0] : roots[1];
      return root / p.substr(label.size());
    };
    if (const auto it = author.find(hole.header.filename().generic_string()); hole.include.quoted && it != author.end())
      for (const auto& p : it->second) {
        const fs::path next = (full(p).parent_path() / hole.include.name).lexically_normal();
        if (!is_file(next) || read_file(full(p)) != read_file(hole.header)) continue;
        for (const auto& [root, label] : roots)
          if (is_inside(next, root)) return label + next.lexically_relative(root).generic_string();
      }
    for (const auto& d : author_dirs)
      for (const auto& [root, label] : roots)
        if (const fs::path p = (d / hole.include.name).lexically_normal(); is_inside(p, root) && is_file(p)) return label + p.lexically_relative(root).generic_string();
    return {};
  };
  // Where that file is installed. Another one with its name does not count.
  auto installed_as = [&](const std::string& file, std::string best) {
    const std::string name = fs::path(file).filename().generic_string();
    const auto places = installed.find(name), sources_of = author.find(name);
    if (places == installed.end() || sources_of == author.end()) return best;
    auto is_it = [&](const std::string& p) {
      const size_t same = same_parts(p, file);
      return std::none_of(sources_of->second.begin(), sources_of->second.end(), [&](const auto& s) { return same_parts(p, s) > same; });
    };
    if (!best.empty() && is_it(best)) return best;
    best.clear();
    std::string text;
    for (const auto& [root, label] : roots)
      if (file.starts_with(label)) text = read_file(root / file.substr(label.size()));
    for (const auto& p : places->second)
      if ((best.empty() || p.size() < best.size()) && is_it(p) && read_file(ws.prefix() / p.substr(std::string_view("<prefix>/").size())) == text) best = p;
    return best;
  };

  std::map<std::string, std::set<std::string>> external;  // missing file, headers
  std::set<std::string> perhaps_given;                    // files that an untried target may give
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

    if (!have.empty())
      if (const std::string file = meant(hole); !file.empty()) {
        elsewhere = installed_as(file, elsewhere);
        if (third_party(file) == third_party(have)) have = file;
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

    std::optional<fs::path> by_library;
    std::string unclear;  // a header that may belong to a target that was not tried
    for (size_t i = 0; i < open.size(); ++i) {
      const MissingFile& m = ask(open[i]);
      if (!same_except_letters(m.name, hole.include.name) || !same_file(m.from, hole.header) || m.number != hole.include.line) continue;
      std::string entry = relative(open[i]).generic_string();
      if (!by_library) by_library = have.empty() && elsewhere.empty() ? found_by_library(hole) : fs::path();
      const fs::path& outside = *by_library;
      const std::string stem = lower(open[i].stem().generic_string());
      if (!outside.empty() && !names.untried.empty() && (!names.tried.count(stem) || names.untried.count(stem))) {
        if (unclear.empty()) unclear = entry;
        continue;
      }
      unclear.clear();
      if (have.empty() && elsewhere.empty() && outside.empty()) {
        external[hole.include.name].insert(entry);
        break;
      }
      Finding f;
      f.level = Level::Error;
      f.kind = "missing-header";
      f.subject = module_file(open[i]) ? entry : "#include <" + entry + ">";
      std::string where = "<prefix>/" + hole.header.lexically_relative(ws.prefix()).generic_string() + ":" +
                          std::to_string(hole.include.line);
      if (!outside.empty()) {
        f.message = where + " asks for \"" + hole.include.name + "\". The library's build finds it in " + outside.generic_string() +
                    ", but the package does not give consumers that folder. A dependency is probably PRIVATE and has to be PUBLIC.";
      } else if (!elsewhere.empty()) {
        f.message = where + " asks for \"" + hole.include.name + "\". The file is installed as " + elsewhere +
                    ", and that path does not match.";
        if (!ws.own_prefix()) {
          // A shared prefix such as /usr holds many files with common names.
          f.level = Level::Note;
          f.message += " It may be a different file with the same name.";
        }
      } else {
        f.message = where + " asks for \"" + hole.include.name + "\". It exists as " + have + " but was not installed.";
        if (third_party(have) && !(have.starts_with(roots[0].second) && same_project(ws, have.substr(roots[0].second.size()), hole.header))) {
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
    if (unclear.empty()) continue;
    external[hole.include.name].insert(unclear);
    perhaps_given.insert(hole.include.name);
  }

  for (const auto& [name, users] : external) {
    Finding f{Level::Unchecked, "external-header", name, "", {}};
    f.message = std::to_string(users.size()) + (users.size() == 1 ? " header needs" : " headers need") +
                " this file, and the compiler does not find it here: " + *users.begin() + (users.size() > 1 ? ", ..." : "");
    if (perhaps_given.count(name)) f.message += ". The library's build finds it. A target that was not tried may give it to consumers.";
    report.add(std::move(f));
  }
}

void check_other_targets_headers(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (commands.size() < 2) return;
  constexpr size_t kMaxTries = 25;
  const std::set<fs::path> all = prefix_dirs(ws, commands);
  const Compiler cc{ws};
  std::vector<fs::path> system = cc.system_dirs(commands.front());
  std::erase_if(system, [&](const fs::path& d) { return is_inside(d, ws.prefix()); });  // those of the command itself
  auto in = [](const auto& dirs, const std::string& name) {
    return std::any_of(dirs.begin(), dirs.end(), [&](const fs::path& d) { return is_file(d / name); });
  };
  size_t tries = 0, count = 0;
  Finding f{Level::Note, "missing-header", "", "", {}};
  std::set<fs::path> done;
  for (const auto& dir : all)
    for (const auto& h : list_files(dir)) {
      if (!main_header(h) || private_header(h.lexically_relative(dir)) || !done.insert(h.lexically_normal()).second) continue;
      CompileCommands own;  // of the targets that give the folder of this header
      for (const auto& c : commands) {
        const auto dirs = include_dirs(c);
        if (std::any_of(dirs.begin(), dirs.end(), [&](const fs::path& d) { return is_inside(h, d); })) own.push_back(c);
      }
      if (own.size() == commands.size()) continue;
      for (const auto& inc : include_lines(read_file(h))) {
        if ((inc.quoted && is_file(h.parent_path() / inc.name)) || in(system, inc.name) || !in(all, inc.name)) continue;
        if (std::any_of(own.begin(), own.end(), [&](const auto& c) { return in(include_dirs(c), inc.name); })) continue;
        if (++tries > kMaxTries || interrupted()) break;
        std::string line;
        const bool fails = std::all_of(own.begin(), own.end(), [&](const auto& c) {
          const auto r = cc.preprocess(c, h);
          const MissingFile m = r.ok() ? MissingFile() : missing_file(r.output);
          line = m.line;
          return same_except_letters(m.name, inc.name) && same_file(m.from, h);
        });
        if (!fails) continue;
        if (count++) break;
        const auto there = std::find_if(all.begin(), all.end(), [&](const fs::path& d) { return is_file(d / inc.name); });
        f.subject = "#include <" + shortest_name(h, all).generic_string() + ">";
        f.message = "<prefix>/" + h.lexically_relative(ws.prefix()).generic_string() + ":" + std::to_string(inc.line) + " asks for \"" + inc.name +
                    "\", which is in <prefix>/" + there->lexically_relative(ws.prefix()).generic_string() +
                    ". Only another target gives consumers that folder, and the target of this header does not link to it.";
        f.evidence = {ws.pretty(line)};
        break;
      }
    }
  if (!count) return;
  if (count > 1) f.message += " The same goes for " + std::to_string(count - 1) + (count == 2 ? " more header." : " more headers.");
  report.add(std::move(f));
}

void check_headers_alone(const Workspace& ws, const CompileCommands& commands, const CompileCommands& c_commands, const std::vector<std::vector<std::string>>& explained,
                         const std::vector<std::string>& packages, Report& report) {
  const Compiler cc{ws};
  auto somebody_elses = [&](const fs::path& rel) {
    const std::string first = lower((rel.has_parent_path() ? *rel.begin() : rel.stem()).generic_string());
    return !packages.empty() && std::none_of(packages.begin(), packages.end(), [&](const auto& p) { return lower(p) == first; });
  };
  std::vector<std::string> unclear;
  std::set<fs::path> done;
  for (const auto& d : prefix_dirs(ws, commands))
    for (const auto& h : list_files(d)) {
      fs::path rel = h.lexically_relative(d);
      if (!main_header(h) || private_header(rel) || !done.insert(h).second) continue;
      std::string output;
      bool ok = false, known = false;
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
        // needs-author-flags has already named the flags that this one lacks.
        for (const auto& flags : explained) {
          if (ok || known) break;
          auto with = c;
          for (auto& a : as_arguments(flags)) with.push_back(std::move(a));
          known = cc.compile(with, h, "c++").ok();
        }
      }
      bool only_in_c = false;
      if (ok && !c_commands.empty() && header_for_c(ws, h)) {
        ok = false;
        for (const auto& c : c_commands) {
          const auto r = cc.compile(c, h, "c");
          ok = ok || r.ok();
          if (output.empty()) output = r.output;
          for (const auto& flags : explained) {
            auto with = c;
            for (auto& a : as_arguments(flags)) with.push_back(std::move(a));
            known = known || (!ok && cc.compile(with, h, "c").ok());
          }
        }
        only_in_c = !ok;
      }
      if (ok || known || interrupted()) continue;
      std::string error = first_error(output);
      Finding f{Level::Error, "header-not-standalone", "#include <" + rel.generic_string() + ">",
                std::string("does not compile as the only #include in a ") + (only_in_c ? "C file, although it does in C++." : "file."), {ws.pretty(error)}};
      if (stops_itself(output)) {
        f.level = Level::Unchecked;
        f.message = "stops with its own #error when included directly.";
      } else if (!missing_file(output).name.empty()) {
        continue;  // check_includes has already dealt with it
      }
      if (somebody_elses(rel))
        unclear.push_back(f.subject);
      else
        report.add(std::move(f));
    }
  if (unclear.empty()) return;
  const size_t count = unclear.size();
  if (count > 8) {
    unclear.resize(8);
    unclear.push_back("and " + std::to_string(count - 8) + " more");
  }
  report.add({Level::Unchecked, "header-not-standalone", std::to_string(count) + (count == 1 ? " header" : " headers"),
              std::string(count == 1 ? "does" : "do") + " not compile alone, but may belong to another package in this prefix.", unclear});
}

namespace {

bool defines(const Flags& flags) {
  return std::any_of(flags.begin(), flags.end(), [](const auto& f) { return f.starts_with("-D"); });
}

// The author's build put this file in front of every source file. Its folder
// has moved since, and CMake's precompiled header names other files by their
// full path, so that one is written again.
fs::path forced_file(const Workspace& ws, const std::string& original) {
  std::string moved = replace_all(original, ws.build().generic_string(), ws.build_now().generic_string());
  moved = replace_all(moved, ws.source().generic_string(), ws.source_now().generic_string());
  std::string text = read_file(moved);
  if (!mentions_path(text, ws.source().generic_string()) && !mentions_path(text, ws.build().generic_string())) return moved;
  text = replace_all(text, ws.build().generic_string(), ws.build_now().generic_string());
  text = replace_all(text, ws.source().generic_string(), ws.source_now().generic_string());
  // A build can also name a file that it wrote outside of our folder. Its copy
  // has to stay inside.
  const fs::path file = fs::path(moved).lexically_normal();
  const fs::path copy = ws.root() / "tmp/forced" / (is_inside(file, ws.root()) ? file.lexically_relative(ws.root()) : "outside" / file.relative_path());
  if (!is_inside(copy, ws.root() / "tmp/forced")) return moved;
  write_file(copy, text);
  return copy;
}

// "-include config.h" names a file that the compiler looks for in the folder
// where it runs and in the include folders.
std::string full_name(const Workspace& ws, const std::vector<std::string>& command, const std::string& file) {
  if (fs::path(file).is_absolute()) return file;
  std::vector<fs::path> folders{ws.build()};
  for (const auto& d : include_dirs(command)) folders.push_back(d);
  for (const auto& d : folders) {
    const std::string name = (d / file).lexically_normal().generic_string();
    const std::string now = replace_all(replace_all(name, ws.build().generic_string(), ws.build_now().generic_string()), ws.source().generic_string(), ws.source_now().generic_string());
    if (is_file(now)) return name;
  }
  return file;
}

// What the author's own files are compiled with, most common set first. The
// headers are compiled as C++, so C files give only their macros. At first only
// -std and -D count. With more, also flags such as -mavx2 and files that the
// compiler reads before all others. With only_c, only C files count, and for
// them -std too.
std::vector<Flags> author_flags(const Workspace& ws, bool more, bool only_c = false) {
  std::map<Flags, int> sets;
  for (const auto& c : author_commands(ws)) {
    if (c.empty()) continue;
    const bool c_file = lower(fs::path(c.back()).extension().generic_string()) == ".c";
    if (only_c ? !c_file : more && c_file) continue;
    const bool standard = c_file == only_c;
    std::set<std::string> flags;
    const bool msvc = msvc_style(c);
    for (size_t i = 0; i < c.size(); ++i) {
      if ((c[i].starts_with("-std=") && standard) || (c[i].starts_with("-D") && c[i].size() > 2)) flags.insert(c[i]);
      if (c[i] == "-D" && i + 1 < c.size()) flags.insert("-D" + c[i + 1]);
      if (msvc && c[i].starts_with("/D") && c[i].size() > 2) flags.insert("-D" + c[i].substr(2));
      if (msvc && standard && c[i].size() > 1 && (c[i][0] == '/' || c[i][0] == '-'))
        for (std::string_view name : {"std:", "Zc:", "permissive-", "utf-8"})
          if (std::string_view(c[i]).substr(1).starts_with(name)) flags.insert("/" + c[i].substr(1));
      if (!more) continue;
      if (msvc) {
        if (c[i].starts_with("/arch:") || c[i].starts_with("-arch:")) flags.insert("/" + c[i].substr(1));
        if (c[i].starts_with("/FI") && c[i].size() > 3) flags.insert("/FI" + forced_file(ws, full_name(ws, c, replace_all(c[i].substr(3), "\\", "/"))).generic_string());
        continue;
      }
      // Not those that name files of the build or change only the output.
      if ((c[i].starts_with("-m") || c[i].starts_with("-f")) &&
          std::none_of(std::begin(kOtherFlags), std::end(kOtherFlags), [&](std::string_view f) { return c[i].starts_with(f); }))
        flags.insert(c[i]);
      if (c[i] != "-include") continue;
      size_t file = i + 1;
      if (file < c.size() && c[file] == "-Xclang") ++file;
      if (file < c.size()) flags.insert("-include " + forced_file(ws, full_name(ws, c, c[file])).generic_string());
    }
    ++sets[{flags.begin(), flags.end()}];
  }
  std::vector<std::pair<int, Flags>> order;
  for (const auto& [flags, n] : sets) order.emplace_back(-n, flags);
  std::sort(order.begin(), order.end());
  std::vector<Flags> out;
  for (auto& [n, flags] : order)
    if (!flags.empty() && out.size() < kMaxSets) out.push_back(flags);
  return out;
}

bool has_c_files(const Workspace& ws) {
  const auto commands = author_commands(ws);
  return std::any_of(commands.begin(), commands.end(), [](const auto& c) { return !c.empty() && lower(fs::path(c.back()).extension().generic_string()) == ".c"; });
}

}  // namespace

std::vector<Flags> check_author_flags(const Workspace& ws, const CompileCommands& commands, const CompileCommands& c_commands, Report& report) {
  if (!ws.own_prefix() || commands.empty()) return {};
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

  auto sets = author_flags(ws, false);
  const bool have_flags = !sets.empty();
  if (!have_flags && msvc_style(commands.front()))  // header-only, the author compiled nothing
    sets = {{"/std:c++20"}, {"/std:c++latest"}};
  else if (!have_flags)
    sets = {{"-std=c++20"}, {"-std=c++23"}};
  bool asked_for_more = false;
  std::vector<Flags> c_sets;
  const bool c_files = has_c_files(ws);
  if (c_files)
    for (bool more : {false, true})
      for (auto& f : author_flags(ws, more, true))
        if (std::find(c_sets.begin(), c_sets.end(), f) == c_sets.end()) c_sets.push_back(std::move(f));

  struct Need {
    std::vector<std::string> headers;
    std::string error;
    bool refused = false;  // see below
  };
  std::map<Flags, Need> needs, needs_in_c;
  for (const auto& [size, h] : starts) {
    if (interrupted()) return {};
    std::string error;
    bool ok = false, own_error = false;
    for (size_t i = 0; i < commands.size() && i < kMaxCommands && !ok; ++i) {
      auto r = cc.compile(commands[i], h, "c++");
      ok = r.ok();
      if (!error.empty() || ok) continue;
      error = first_error(r.output);
      own_error = stops_itself(r.output);
    }
    if (ok) {  // but a C compiler can lack something that C++ has by itself
      if (c_commands.empty() || c_sets.empty() || !header_for_c(ws, h)) continue;
      auto as_c = [&](const Flags& extra) {
        return std::any_of(c_commands.begin(), c_commands.end(), [&](auto c) {
          for (auto& a : as_arguments(extra)) c.push_back(std::move(a));
          const auto r = cc.compile(c, h, "c");
          if (extra.empty() && error.empty()) error = first_error(r.output);
          return r.ok();
        });
      };
      error.clear();
      if (as_c({})) continue;
      const auto set = std::find_if(c_sets.begin(), c_sets.end(), as_c);
      if (set == c_sets.end()) continue;
      Flags keep = *set;
      for (const auto& f : *set) {
        auto fewer = keep;
        fewer.erase(std::find(fewer.begin(), fewer.end(), f));
        if (as_c(fewer)) keep = fewer;
      }
      Need& need = needs_in_c[keep];
      if (need.headers.empty()) need.error = error;
      need.headers.push_back(shortest_name(h, dirs).generic_string());
      continue;
    }
    // A target that gives consumers the folder of this header.
    auto command = std::find_if(commands.begin(), commands.end(), [&](const auto& c) {
      const auto folders = include_dirs(c);
      return std::any_of(folders.begin(), folders.end(), [&](const fs::path& d) { return is_inside(h, d); });
    });
    if (command == commands.end()) command = commands.begin();
    bool as_c = false;
    auto compile = [&](std::vector<std::string> c, const Flags& extra) {
      if (as_c) std::erase_if(c, [](const auto& a) { return contains(a, "std=c++") || contains(a, "std=gnu++") || contains(a, "std:c++"); });
      for (auto& a : as_arguments(extra)) c.push_back(std::move(a));
      return cc.compile(c, h, as_c ? "c" : "c++");
    };
    auto works = [&](const Flags& extra) { return compile(*command, extra).ok(); };
    auto set = std::find_if(sets.begin(), sets.end(), works);
    if (set == sets.end() && have_flags && !asked_for_more) {
      asked_for_more = true;
      const auto more = author_flags(ws, true);
      const auto old = static_cast<std::ptrdiff_t>(sets.size());
      for (const auto& m : more)
        if (std::find(sets.begin(), sets.end(), m) == sets.end()) sets.push_back(m);
      set = std::find_if(sets.begin() + old, sets.end(), works);
    }
    if (set == sets.end()) {  // a C header can be no C++ at all
      if (!c_files) continue;
      as_c = true;
      for (size_t i = 0; i < commands.size() && i < kMaxCommands && !ok; ++i) ok = compile(commands[i], {}).ok();
      if (ok) continue;
      set = std::find_if(c_sets.begin(), c_sets.end(), works);
      if (set == c_sets.end()) continue;
      const auto r = compile(*command, {});
      error = first_error(r.output);
      own_error = stops_itself(r.output);
    }
    // Name the flags that matter.
    Flags keep = *set;
    for (const auto& f : *set) {
      auto fewer = keep;
      fewer.erase(std::find(fewer.begin(), fewer.end(), f));
      if (works(fewer)) keep = fewer;
    }
    Need& need = needs[keep];
    if (need.headers.empty()) need.error = error;
    need.headers.push_back(shortest_name(h, dirs).generic_string());
    // Some headers say themselves that only the library may include them. If the
    // message names the macro, it asks the user for it.
    if (own_error && defines(keep) && std::none_of(keep.begin(), keep.end(), [&](const std::string& f) {
          return f.starts_with("-D") && contains(error, f.substr(2, f.find('=') - 2));
        }))
      need.refused = true;
  }

  std::vector<Flags> out;
  for (const auto& [flags, need] : needs) {
    out.push_back(flags);
    const std::string shown = ws.pretty(replace_all(replace_all(join(flags, " "), (ws.root() / "tmp/forced/outside").generic_string(), ""), (ws.root() / "tmp/forced").generic_string(), ws.root().generic_string()));
    Finding f{Level::Error, "needs-author-flags", "#include <" + need.headers.front() + ">", "", {ws.pretty(need.error)}};
    if (flags.size() == 1 && contains(shown, "cmake_pch"))
      f.message = "compiles only after the precompiled header of the author's build. Consumers do not have that.";
    else
      f.message = "compiles with " + shown + ", which " +
                  (have_flags ? "the author's build uses. No target passes it on to consumers."
                              : "no target asks for. A consumer with the compiler's default does not get it.");
    if (need.headers.size() > 1) f.message += " The same goes for " + std::to_string(need.headers.size() - 1) + " more.";
    // Consumers often choose a standard themselves, but not a macro.
    if (!defines(flags)) f.level = Level::Note;
    if (need.refused) {
      f.level = Level::Note;
      f.message = "stops with its own #error for everybody who does not set " + shown + ". It may not be meant for users.";
    }
    report.add(std::move(f));
  }
  for (const auto& [flags, need] : needs_in_c) {
    out.push_back(flags);
    Finding f{defines(flags) ? Level::Error : Level::Note, "needs-author-flags", "#include <" + need.headers.front() + ">",
              "compiles as C++, but as C only with " + ws.pretty(join(flags, " ")) + ", which the author's build uses. No target passes it on to C programs.", {ws.pretty(need.error)}};
    if (need.headers.size() > 1) f.message += " The same goes for " + std::to_string(need.headers.size() - 1) + " more.";
    report.add(std::move(f));
  }
  return out;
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
