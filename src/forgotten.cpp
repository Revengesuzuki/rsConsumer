// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "cmake_files.h"
#include "commands.h"
#include "includes.h"

namespace {

bool public_folder(const fs::path& p) { return any_part(p, {"include", "includes", "inc", "api"}); }

// True for toy-1.0, but not for toy1 or utf8.
bool has_version(const std::string& folder) {
  for (size_t i = 1; i + 1 < folder.size(); ++i)
    if (folder[i] == '.' && std::isdigit(static_cast<unsigned char>(folder[i - 1])) && std::isdigit(static_cast<unsigned char>(folder[i + 1]))) return true;
  return false;
}

struct Count {
  size_t found = 0, missing = 0;
};

// Which public headers of the source were installed.
struct SourceHeaders {
  std::map<fs::path, bool> headers;  // path in the source, and if a consumer gets it
  std::map<fs::path, Count> folders;
  // The folders that the installed paths start from, such as include. The
  // counts are for everything below them.
  std::map<fs::path, Count> roots;
  std::string cmake;  // the text of all CMake files

  bool named(const fs::path& header) const {
    if (has_word(cmake, header.filename().generic_string())) return true;
    // foreach(name toy net) with ${name}.h
    return contains(cmake, "}" + header.extension().generic_string()) && has_argument(header.stem().generic_string());
  }

  // True if a CMake file mentions the folder of the header and nothing from
  // that folder was installed. It may belong to an option that is off.
  bool folder_is_off(const fs::path& header) const {
    const fs::path folder = header.parent_path();
    if (folder.empty() || folders.at(folder).found) return false;
    const fs::path above = folder.parent_path().filename();
    return has_argument((above / folder.filename()).generic_string());
  }

  // True if name is an argument of a command, or some whole parts of a path.
  bool has_argument(const std::string& name) const {
    auto border = [&](size_t i) { return i >= cmake.size() || contains(" \t\r\n()\";/", cmake.substr(i, 1)); };
    for (size_t at = 0; (at = cmake.find(name, at)) != cmake.npos; ++at)
      if ((at == 0 || border(at - 1)) && border(at + name.size())) return true;
    return false;
  }

  size_t installed_below(const fs::path& folder) const {
    size_t n = 0;
    for (const auto& [header, found] : headers) n += found && (folder.empty() || is_inside(header, folder));
    return n;
  }

  // The smallest known part of the source where this one is an exception.
  const std::pair<const fs::path, Count>* mostly_installed(const fs::path& header) const {
    const std::pair<const fs::path, Count>* best = nullptr;
    for (const auto& root : roots) {
      const auto& [folder, n] = root;
      if (!folder.empty() && !is_inside(header, folder)) continue;
      if (!n.found || (best && best->second.found <= n.found)) continue;
      if (public_folder(folder)) {
        if (n.missing != 1 && n.missing * 4 > n.found) continue;
      } else {
        // Other folders hold private headers and tools too, so ask for more.
        // Nothing at all from sandbox/ means that sandbox/ is not for users.
        const fs::path below = folder.empty() ? header : header.lexically_relative(folder);
        if (n.found < 4 || n.missing * 4 > n.found) continue;
        if (below.has_parent_path() && !installed_below(folder / *below.begin())) continue;
      }
      best = &root;
    }
    return best;
  }
};

// True if the header belongs to a component that has to be asked for.
bool left_out(const Workspace& ws, const fs::path& header) {
  const fs::path file = ws.source() / header;
  return std::any_of(ws.left_out().begin(), ws.left_out().end(), [&](const auto& c) {
    return std::any_of(c.second.begin(), c.second.end(), [&](const std::string& f) { return is_inside(file, f); });
  });
}

SourceHeaders compare_headers(const Workspace& ws, const CompileCommands& commands) {
  std::map<std::string, std::vector<std::pair<fs::path, std::string>>> installed;  // file name, below an include folder
  for (const auto& d : prefix_dirs(ws, commands))
    for (const auto& p : list_files(d))
      installed[p.filename().generic_string()].emplace_back(p, p.lexically_relative(d).generic_string());

  SourceHeaders out;
  const auto files = list_files(ws.source_now());
  std::set<std::string> names;
  for (const auto& p : files) names.insert(p.filename().generic_string());
  std::set<std::string> renamed;  // the text of headers that have another name in the source
  for (const auto& [name, places] : installed)
    if (!names.count(name))
      for (const auto& [file, below] : places)
        if (main_header(file)) renamed.insert(read_file(file));

  for (const auto& p : files) {
    const fs::path rel = p.lexically_relative(ws.source_now());
    if (rel.generic_string().starts_with(".git/")) continue;
    if (p.extension() == ".cmake" || p.filename() == "CMakeLists.txt") out.cmake += read_file(p) + "\n";
    if (!main_header(p) || third_party(rel) || private_header(rel)) continue;
    bool found = false;
    if (auto it = installed.find(p.filename().generic_string()); it != installed.end())
      for (const auto& [file, below] : it->second) {
        const std::string path = rel.generic_string();
        if (same_or_below(path, below)) {
          found = true;
          const std::string root = path.substr(0, path.size() - below.size());
          out.roots.try_emplace(root.empty() ? root : root.substr(0, root.size() - 1));
        } else if (read_file(file) == read_file(p)) {  // installed below another folder
          found = true;
          out.roots.try_emplace(rel.parent_path());
        }
      }
    out.headers.emplace(rel, found || (!renamed.empty() && renamed.count(read_file(p))));
  }
  for (const auto& [header, found] : out.headers) {
    Count& near = out.folders[header.parent_path()];
    if (!found && left_out(ws, header)) continue;
    ++(found ? near.found : near.missing);
    for (auto& [root, n] : out.roots)
      if (root.empty() || is_inside(header, root)) ++(found ? n.found : n.missing);
  }
  return out;
}

// Public headers of libraries that are made in a subfolder and given to
// consumers with an include folder, by target, if none of them was installed.
std::map<std::string, std::vector<fs::path>> headers_of_parts(const Workspace& ws, const SourceHeaders& all) {
  if (!all.installed_below({})) return {};
  const auto targets = exported_targets(ws.prefix());
  auto linked = [&](const std::string& name, auto list) {
    return std::any_of(targets.begin(), targets.end(), [&](const auto& t) { return std::find((t.*list).begin(), (t.*list).end(), name) != (t.*list).end(); });
  };
  std::map<fs::path, std::string> parts;  // folder, target
  for (const auto& p : list_files(ws.source_now())) {
    const fs::path folder = p.parent_path().lexically_relative(ws.source_now());
    if (p.filename() != "CMakeLists.txt" || folder == "." || third_party(folder) || !is_file(ws.build_now() / folder / "cmake_install.cmake")) continue;
    std::string project;
    for (const auto& c : parse_cmake(read_file(p))) {
      if (c.args.empty()) continue;
      if (c.name == "project") project = c.args[0];
      if (c.name != "add_library") continue;
      const std::string name = project.empty() ? c.args[0] : replace_all(c.args[0], "${PROJECT_NAME}", project);
      for (const auto& t : targets)
        if ((t.name == name || t.name.ends_with("::" + name)) && !t.include_dirs.empty() &&
            (!linked(t.name, &ExportedTarget::linker_only) || linked(t.name, &ExportedTarget::links)))
          parts.emplace(folder, t.name);
    }
  }
  std::map<std::string, std::vector<fs::path>> out;
  std::set<std::string> installed;
  for (const auto& [header, found] : all.headers) {
    if (!public_folder(header.parent_path())) continue;
    auto part = parts.end();
    for (fs::path folder = header.parent_path(); part == parts.end() && !folder.empty(); folder = folder.parent_path()) part = parts.find(folder);
    if (part == parts.end()) continue;
    out[part->second].push_back(header);
    if (found) installed.insert(part->second);
  }
  for (const auto& name : installed) out.erase(name);
  return out;
}

std::vector<std::string> included_names(const std::string& text) {
  std::vector<std::string> out;
  for (const auto& inc : include_lines(text)) out.push_back(inc.name);
  return out;
}

// The same for prose, where #include can stand anywhere in a line.
std::vector<std::string> quoted_includes(std::string text) {
  for (const auto& [from, to] : {std::pair{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}}) text = replace_all(std::move(text), from, to);
  std::vector<std::string> out;
  for (size_t at = 0; (at = text.find('#', at)) != text.npos;) {
    at = text.find_first_not_of(" \t", at + 1);
    if (at == text.npos || text.compare(at, 7, "include") != 0) continue;
    at = text.find_first_not_of(" \t", at + 7);
    if (at == text.npos || (text[at] != '<' && text[at] != '"')) continue;
    const size_t end = text.find_first_of(text[at] == '<' ? ">\n" : "\"\n", at + 1);
    if (end != text.npos && text[end] != '\n' && end > at + 1) out.push_back(text.substr(at + 1, end - at - 1));
  }
  return out;
}

}  // namespace

void check_documented_headers(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (!ws.own_prefix() || commands.empty()) return;
  const auto dirs = prefix_dirs(ws, commands);
  const auto system = Compiler{ws}.system_dirs(commands.front());
  const auto author = author_include_dirs(ws);
  auto found = [&](const std::string& name) {
    auto in = [&](const fs::path& d) { return is_file(d / name); };
    if (std::any_of(dirs.begin(), dirs.end(), in)) return true;
    // An older copy of the library itself can be installed on this machine.
    return std::any_of(system.begin(), system.end(), in) && std::none_of(author.begin(), author.end(), in);
  };

  const SourceHeaders all = compare_headers(ws, commands);
  // What the README, the manual and the examples tell users to include. A later
  // kind replaces the place that an earlier one gave.
  enum Kind { Example, Part, Manual, Readme };
  std::map<std::string, std::pair<Kind, std::string>> wanted;  // header, where it is asked for
  for (const auto& p : list_files(ws.source_now())) {
    const fs::path rel = p.lexically_relative(ws.source_now()), folder = rel.parent_path();
    if (rel.generic_string().starts_with(".git/")) continue;
    if (any_part(folder, {"_deps", "third_party", "thirdparty", "external", "extern", "vendor", "deps"})) continue;
    const std::string ext = lower(p.extension().string());
    Kind kind = Example;
    if (folder.empty() && lower(rel.generic_string()).starts_with("readme"))
      kind = Readme;
    else if (lower(p.filename().generic_string()).starts_with("readme") && is_file(p.parent_path() / "CMakeLists.txt"))
      kind = Part;  // of the project, in a folder of its own
    else if (any_part(folder.empty() ? folder : *folder.begin(), {"doc", "docs", "documentation", "man", "manual"}) &&
             (ext == ".md" || ext == ".rst" || ext == ".txt" || ext == ".adoc" || ext == ".html" || ext == ".3"))
      kind = Manual;
    else if (!any_part(folder, {"example", "examples", "sample", "samples", "tutorial"}) ||
             !(ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx"))
      continue;
    for (const auto& name : kind == Example ? included_names(read_file(p)) : quoted_includes(read_file(p))) {
      auto [it, fresh] = wanted.try_emplace(name, kind, rel.generic_string());
      if (!fresh && kind > it->second.first) it->second = {kind, rel.generic_string()};
    }
  }
  auto finding = [](Level level, const std::string& name, const std::string& place, const std::string& file, const std::string& end) {
    return Finding{level, "documented-header", "#include <" + name + ">",
                   "is what <source>/" + place + " tells users to write. The file exists as " + file + " but was not installed" + end, {}};
  };
  std::vector<Finding> notes, elsewhere;
  for (const auto& [name, source] : wanted) {
    const auto& [kind, place] = source;
    if (contains(name, "..") || found(name)) continue;
    // It may be installed below another folder, next to a namesake that is not.
    const auto moved = std::find_if(all.headers.begin(), all.headers.end(), [&](const auto& h) {
      return h.second && same_or_below(h.first.generic_string(), name);
    });
    bool done = moved != all.headers.end();
    // <toy.h> can mean several files, but a folder in the name says which one.
    // The folder can also be one that only the installed files have.
    if (kind != Example && contains(name, "/"))
      for (const auto& p : list_files(ws.prefix()))
        if (done ? p.filename() == moved->first.filename() && read_file(p) == read_file(ws.source_now() / moved->first)
                 : header_like(p) && same_or_below(p.lexically_relative(ws.prefix()).generic_string(), name)) {
          done = true;
          elsewhere.push_back({Level::Note, "documented-header", "#include <" + name + ">",
                               "is what <source>/" + place + " tells users to write. The file is installed as <prefix>/" +
                                   p.lexically_relative(ws.prefix()).generic_string() + ", and consumers do not find it by that name.", {}});
          break;
        }
    for (const auto& [rel, installed] : all.headers) {
      if (done) break;
      const std::string path = rel.generic_string();
      if (installed || !same_or_below(path, name)) continue;
      // Examples can use private headers. So the header has to come from a
      // folder whose other headers were installed under the same names.
      const fs::path from = ws.source_now() / path.substr(0, path.size() - name.size());
      size_t siblings = 0;
      for (const auto& d : dirs)
        for (const auto& p : list_files(d)) siblings += main_header(p) && fs::exists(from / p.lexically_relative(d));
      if (!siblings && kind < Manual) continue;
      // The header may belong to an option that is off. Then this is only a note.
      const Count near = all.folders.at(rel.parent_path());
      const bool exception = (near.found && near.missing <= near.found) || all.mostly_installed(rel);
      const bool forgotten = kind == Readme && exception && !all.named(rel) && !all.folder_is_off(rel);
      if (forgotten)
        report.add(finding(Level::Error, name, place, "<source>/" + path,
                           ", unlike others from the same folder. No CMake file mentions it."));
      else
        notes.push_back(finding(Level::Note, name, place, "<source>/" + path, siblings ? ", unlike others from the same folder." : "."));
      done = true;
    }
    // Headers that CMake writes, such as foo.hpp from foo.hpp.in.
    if (done || kind < Manual || fs::path(name).is_absolute()) continue;
    for (const auto& d : author)
      if (is_inside(d, ws.build_now()) && is_file(d / name)) {
        notes.push_back(finding(Level::Note, name, place, "<build>/" + (d / name).lexically_relative(ws.build_now()).generic_string(), "."));
        break;
      }
  }
  if (!elsewhere.empty()) {
    if (elsewhere.size() > 1) elsewhere[0].message += " The same goes for " + std::to_string(elsewhere.size() - 1) + " more.";
    report.add(std::move(elsewhere[0]));
  }
  if (notes.size() <= 2) {
    for (auto& n : notes) report.add(std::move(n));
    return;
  }
  Finding all_notes{Level::Note, "documented-header", std::to_string(notes.size()) + " headers",
                    "are what the README, the manual or the examples tell users to include, but were not installed. They "
                    "may belong to options that are off.", {}};
  for (const auto& n : notes) all_notes.evidence.push_back(n.subject);
  if (notes.size() > 8) {
    all_notes.evidence.resize(8);
    all_notes.evidence.push_back("and " + std::to_string(notes.size() - 8) + " more");
  }
  report.add(std::move(all_notes));
}

bool check_no_headers(const Workspace& ws, Report& report) {
  if (!ws.own_prefix()) return false;
  for (const auto& p : list_files(ws.prefix()))
    if (module_file(p) || (header_like(p) && (main_header(p) || is_inside(p, ws.prefix() / "include")))) return false;
  std::vector<std::string> have, in_public;
  for (const auto& p : list_files(ws.source_now())) {
    fs::path rel = p.lexically_relative(ws.source_now());
    if (!main_header(p) || third_party(rel) || private_header(rel)) continue;
    have.push_back("<source>/" + rel.generic_string());
    if (public_folder(rel.parent_path())) in_public.push_back(have.back());
  }
  if (!in_public.empty()) have = in_public;
  if (have.empty()) return false;
  const size_t count = have.size();
  if (count > 5) have.resize(5);
  report.add({Level::Error, "no-headers", "installed files",
              "contain no header at all, but the source has " + std::to_string(count) +
                  (in_public.empty() ? "." : " in a public folder."), have});
  return true;
}

void check_unreachable_headers(const Workspace& ws, const CompileCommands& commands, const std::vector<fs::path>& installed, Report& report) {
  if (!ws.own_prefix()) return;
  const auto dirs = prefix_dirs(ws, commands);
  std::vector<fs::path> real, sources;
  for (const auto& d : dirs)
    if (fs::is_directory(d)) real.push_back(real_path(d));
  std::vector<fs::path> lost, versioned;
  for (const auto& p : installed) {
    if (!main_header(p)) continue;
    const fs::path file = real_path(p);
    fs::path below;  // the shortest path after #include
    for (const auto& d : real)
      if (is_inside(file, d))
        if (const fs::path rel = file.lexically_relative(d); below.empty() || rel.generic_string().size() < below.generic_string().size()) below = rel;
    if (below.empty()) {
      lost.push_back(p);
      continue;
    }
    fs::path without;
    for (const auto& part : below)
      if (!has_version(part.generic_string()) || part == below.filename()) without /= part;
    if (without == below || std::any_of(dirs.begin(), dirs.end(), [&](const auto& d) { return is_file(d / without); })) continue;
    if (sources.empty())
      for (const auto& s : list_files(ws.source_now())) sources.push_back(s.lexically_relative(ws.source_now()));
    auto in_source = [&](const fs::path& name) {
      return std::any_of(sources.begin(), sources.end(), [&](const auto& s) { return same_or_below(s.generic_string(), name.generic_string()); });
    };
    if (in_source(without) && !in_source(below)) versioned.push_back(below);
  }
  auto more = [](size_t n) { return n > 1 ? " The same goes for " + std::to_string(n - 1) + " more." : std::string(); };
  if (!lost.empty())
    report.add({Level::Note, "headers-unreachable", "<prefix>/" + lost[0].lexically_relative(ws.prefix()).generic_string(),
                "is installed, but no target gives consumers a folder that leads to it." + more(lost.size()), {}});
  if (!versioned.empty())
    report.add({Level::Note, "headers-unreachable", "#include <" + versioned[0].generic_string() + ">",
                "is the only name by which consumers find this header. It has a version in it, and the source does not. A target probably has to "
                "give the folder with the version." + more(versioned.size()), {}});
}

void check_left_behind(const Workspace& ws, const CompileCommands& commands, Report& report) {
  if (!ws.own_prefix()) return;
  const SourceHeaders all = compare_headers(ws, commands);

  // Source files of the author's build that include a header of their own name.
  std::map<std::string, std::vector<std::string>> compiled;  // stem, included names
  for (const auto& c : build_commands(ws.build_now(), ws.build(), ws.config())) {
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

  // The folder to name in the note, and what is missing below it.
  std::map<fs::path, std::vector<fs::path>> exceptions, built;
  // include/ is for users. If nothing in it was installed, but other headers
  // were, somebody may have forgotten it.
  const bool whole_folder = !all.installed_below("include") && all.installed_below({});
  // A finding about an #include line has already named some of them.
  auto reported = [&](const fs::path& header) {
    const std::string text = "It exists as <source>/" + header.generic_string() + " ";
    return std::any_of(report.findings.begin(), report.findings.end(), [&](const Finding& f) {
      return f.level == Level::Error && f.kind == "missing-header" && contains(f.message, text);
    });
  };
  for (const auto& [header, found] : all.headers) {
    if (found || reported(header) || left_out(ws, header)) continue;
    const fs::path folder = header.parent_path();
    const Count near = all.folders.at(folder);
    if (near.found >= 4 && near.missing * 4 <= near.found)
      exceptions[folder].push_back(header);
    else if (const auto* root = all.mostly_installed(header))
      exceptions[root->first].push_back(header);
    else if (whole_folder && is_inside(header, "include") && !all.named(header))
      exceptions["include"].push_back(header);
    // A header whose source file is in the library looks public too, unless
    // most of the folder is missing.
    else if (near.missing <= near.found && has_source(header))
      built[folder].push_back(header);
  }
  for (const auto& [target, headers] : headers_of_parts(ws, all)) {
    const fs::path folder = headers.front().parent_path();
    if (std::any_of(headers.begin(), headers.end(), [&](const fs::path& h) {
          return reported(h) || left_out(ws, h) || std::any_of(exceptions.begin(), exceptions.end(), [&](const auto& e) { return is_inside(h, e.first); });
        }))
      continue;
    fs::path shown;  // one/include for one/include/toy/one
    for (const auto& part : folder) {
      shown /= part;
      if (public_folder(part)) break;
    }
    report.add({Level::Note, "left-behind", "<source>/" + shown.generic_string(),
                "has the headers of target " + target + ", and " + (headers.size() == 1 ? "its only one was not" : "none of them was") + " installed.", {}});
  }
  for (const auto* notes : {&exceptions, &built})
    for (const auto& [folder, headers] : *notes) {
      const size_t found = all.installed_below(folder);
      std::vector<std::string> names;
      bool named = false;
      for (const auto& h : headers) {
        named = named || all.named(h);
        names.push_back(folder.empty() ? h.generic_string() : h.lexically_relative(folder).generic_string());
      }
      const bool one = names.size() == 1;
      const size_t more = names.size() > 8 ? names.size() - 8 : 0;
      if (more) names.resize(8);
      const std::string list = join(names, ", ") + (more ? " and " + std::to_string(more) + " more" : "");
      std::string message = !found ? "headers of other folders were installed, but none of this one: " + list
                                   : std::to_string(found) + (found == 1 ? " header" : " headers") + " in this folder " +
                                         (found == 1 ? "was" : "were") + " installed and " + list + (one ? " was not" : " were not");
      message += notes == &built ? ", but the source file of the same name was compiled." : ".";
      if (!named) message += one ? " No CMake file mentions it." : " No CMake file mentions them.";
      report.add({Level::Note, "left-behind", folder.empty() ? "<source>" : "<source>/" + folder.generic_string(), message, {}});
    }
}
