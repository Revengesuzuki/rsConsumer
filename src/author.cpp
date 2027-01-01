// SPDX-License-Identifier: GPL-3.0-or-later
#include "author.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <thread>

#include "cmake_files.h"

namespace {

// A variable of the environment that is set until the end of a block.
struct Variable {
  Variable(const char* n, const std::string& value) : name(n), old(get_env(n)) { set_env(n, value); }
  ~Variable() { set_env(name, old); }
  Variable(const Variable&) = delete;
  Variable& operator=(const Variable&) = delete;
  const char* name;
  std::string old;
};

constexpr const char* kTempVariables[] = {"TMPDIR", "TMP", "TEMP"};

std::string tail(const std::string& output, size_t lines) {
  auto all = split_lines(output);
  size_t from = all.size() > lines ? all.size() - lines : 0;
  std::string out;
  for (size_t i = from; i < all.size(); ++i) out += "\n  " + all[i];
  return out;
}

bool sets(const std::vector<std::string>& args, std::string_view name) {
  for (const auto& a : args)
    if (a.starts_with("-D" + std::string(name) + "=") || a.starts_with("-D" + std::string(name) + ":"))
      return true;
  return false;
}

}  // namespace

void step(const Options& opt, std::string_view what) {
  if (!opt.quiet) std::cerr << "rsconsumer: " << what << "\n";
}

// A full path to a place in the source leads to the same place in the copy. The
// build could change the files of the user through it.
static void copy_link(const fs::path& link, const fs::path& to, const fs::path& top, const fs::path& new_top, std::error_code& ec) {
  const fs::path target = fs::read_symlink(link, ec);
  if (ec) return;
  std::error_code no;
  const fs::path place = target.is_absolute() ? fs::weakly_canonical(target.parent_path(), no) / target.filename() : fs::path();
  if (no || place.empty() || !is_inside(place, top)) return fs::copy_symlink(link, to, ec);
  const fs::path moved = (new_top / place.lexically_relative(top)).lexically_normal();
  if (fs::is_directory(target, no)) fs::create_directory_symlink(moved, to, ec);
  else fs::create_symlink(moved, to, ec);
}

// Links stay links. What is neither a file nor a folder is left out, such as the
// socket that Git keeps in .git while it watches the files.
static void copy_below(const fs::path& from, const fs::path& to, const fs::path& without, const fs::path& top, const fs::path& new_top) {
  std::error_code ec;
  auto check = [&](const fs::path& p) {
    if (ec) throw CheckStopped("cannot copy the source, " + p.generic_string() + ": " + ec.message());
  };
  fs::create_directory(to, ec);
  check(from);
  for (fs::directory_iterator it(from, ec), end; ; it.increment(ec)) {
    check(from);
    if (it == end) return;
    const fs::path& p = it->path();
    if (p == without) continue;
    const auto type = it->symlink_status(ec).type();
    if (!ec && type == fs::file_type::symlink) copy_link(p, to / p.filename(), top, new_top, ec);
    else if (!ec && type == fs::file_type::regular) fs::copy_file(p, to / p.filename(), ec);
    check(p);
    // Visual Studio's library has a type of its own for the junctions of Windows.
    std::error_code no;
    if (type == fs::file_type::directory || (type != fs::file_type::symlink && fs::is_directory(p, no))) copy_below(p, to / p.filename(), without, top, new_top);
    if (interrupted()) throw CheckStopped("interrupted");
  }
}

void copy_folder(const fs::path& from, const fs::path& to, const fs::path& without) { copy_below(from, to, without, from, to); }

std::vector<std::string> library_args(const Options& opt) {
  std::vector<std::string> args;
  if (!opt.generator.empty()) args = {"-G", opt.generator};
  if (!sets(opt.cmake_args, "CMAKE_BUILD_TYPE")) args.push_back("-DCMAKE_BUILD_TYPE=Release");
  if (!sets(opt.cmake_args, "BUILD_TESTING")) args.push_back("-DBUILD_TESTING=OFF");
  args.insert(args.end(), opt.cmake_args.begin(), opt.cmake_args.end());
  return args;
}

std::string parallel_jobs(const Options& opt) {
  return std::to_string(opt.jobs > 0 ? opt.jobs : static_cast<int>(std::max(1u, std::thread::hardware_concurrency())));
}

std::string reason(const RunResult& r) {
  if (interrupted()) return ", because it was interrupted";
  if (r.timed_out) return ": time limit reached";
  auto lines = split_lines(r.output);
  for (size_t i = 0; i < lines.size(); ++i)
    if (lines[i].starts_with("CMake Error") || contains(lines[i], " error: ") ||
        contains(lines[i], " error C") || contains(lines[i], " error LNK")) {
      std::string out;
      for (size_t j = i; j < lines.size() && j < i + 12; ++j) out += "\n  " + lines[j];
      return out;
    }
  return tail(r.output, 12);
}

std::string left_out_text(const std::map<std::string, std::vector<std::string>>& components) {
  std::vector<std::string> names;
  for (const auto& [name, files] : components) names.push_back(name);
  return "cmake --install leaves out component" + std::string(names.size() == 1 ? " " : "s ") + join(names, ", ") + ", because the install rules say EXCLUDE_FROM_ALL.";
}

std::string build_type(const Options& opt) {
  std::string type = "Release";
  for (const auto& a : opt.cmake_args)  // the last one wins, as in CMake
    if (a.starts_with("-DCMAKE_BUILD_TYPE=") || a.starts_with("-DCMAKE_BUILD_TYPE:")) type = a.substr(std::min(a.find('='), a.size() - 1) + 1);
  return type;
}

// The folders where CMake keeps the package registry of the user. On Windows
// these are keys in the registry of the system.
static std::vector<fs::path> registry_folders() {
#ifdef _WIN32
  return package_registry_keys();
#else
  std::vector<fs::path> found;
  const fs::path home = get_env("HOME");
  std::error_code ec;
  if (!home.is_absolute()) return found;
  for (const fs::path& p : {home / ".cmake", home / ".cmake/packages"})
    if (fs::is_directory(p, ec)) found.push_back(p);
  for (const auto& e : fs::directory_iterator(home / ".cmake/packages", ec))
    if (!e.is_symlink(ec) && e.is_directory(ec)) found.push_back(e.path());
  return found;
#endif
}

// A project can ask CMake to write its build folder down in the home folder of
// the user. That folder is gone soon, so the entry goes too. Entries for other
// folders stay.
void Workspace::forget_registration() const {
#ifdef _WIN32
  forget_packages(root_, had_registry_);
#else
  const auto folders = registry_folders();
  std::error_code ec;
  for (size_t i = 2; i < folders.size(); ++i) {
    std::vector<fs::path> ours;
    for (const auto& e : fs::directory_iterator(folders[i], ec)) {
      if (e.is_symlink(ec) || !e.is_regular_file(ec) || e.file_size(ec) > 10000) continue;
      const auto lines = split_lines(read_file(e.path()));
      if (!lines.empty() && fs::path(lines[0]).is_absolute() && is_inside(lines[0], root_)) ours.push_back(e.path());
    }
    for (const auto& p : ours) fs::remove(p, ec);
  }
  // Only what is empty and was not there before. remove() keeps the others.
  for (auto p = folders.rbegin(); p != folders.rend(); ++p)
    if (std::find(had_registry_.begin(), had_registry_.end(), *p) == had_registry_.end()) fs::remove(*p, ec);
#endif
}

// A second workspace is made beside the first one and not in its tmp folder.
static fs::path common_temp;
static int workspaces = 0;

Workspace::Workspace(const Options& opt) : opt_(opt), had_registry_(registry_folders()) {
  if (workspaces == 0) common_temp = real_path(fs::temp_directory_path());
  const fs::path tmp = common_temp;
  if (!opt.source.empty() && is_inside(tmp, real_path(opt.source)))
    throw CheckStopped("the temporary folder " + tmp.generic_string() +
                       " is inside the source folder. Set TMPDIR to another place.");
  // CMake takes these for patterns, lists, variables or escapes, also in files
  // that it writes itself.
  constexpr const char* special = "[];\"$\\|<>";
  if (tmp.generic_string().find_first_of(special) != std::string::npos)
    throw CheckStopped("CMake cannot work in the temporary folder " + tmp.generic_string() +
                       ", because of a special character in its path. Set TMPDIR to another place.");
  if (!opt.prefix.empty() && real_path(opt.prefix).generic_string().find_first_of(special) != std::string::npos)
    throw CheckStopped("CMake cannot load packages from " + real_path(opt.prefix).generic_string() +
                       ", because of a special character in the path.");
  root_ = make_temp_folder(tmp);
  ++workspaces;
  // Compilers that are killed leave their temporary files behind. Keep those
  // in our folder too.
  fs::create_directory(root_ / "tmp");
  for (size_t i = 0; i < std::size(kTempVariables); ++i) {
    old_temp_[i] = get_env(kTempVariables[i]);
    set_env(kTempVariables[i], (root_ / "tmp").string());
  }
  src0_ = root_ / "author/src";
  build0_ = root_ / "author/build";
  prefix0_ = opt.prefix.empty() ? root_ / "author/prefix" : real_path(opt.prefix);
  moved_ = root_ / "moved";
  hidden_ = root_ / "hidden";
}

Workspace::~Workspace() {
  --workspaces;
  for (size_t i = 0; i < std::size(kTempVariables); ++i) set_env(kTempVariables[i], old_temp_[i]);
  if (opt_.keep) {
    std::cerr << "rsconsumer: kept " << root_.generic_string() << "\n";
    return;
  }
  if (own_) forget_registration();
  if (!remove_folder(root_)) std::cerr << "rsconsumer: could not remove " << root_.generic_string() << "\n";
}

void Workspace::copy_source() {
  own_ = true;
  if (!is_file(opt_.source / "CMakeLists.txt"))  // before the copy, the folder can be a large one
    throw CheckStopped("there is no CMakeLists.txt in " + opt_.source.generic_string());
  step(opt_, "copying the source");
  fs::create_directories(src0_.parent_path());
  // A workflow has only one folder, so the other version can be inside of it.
  copy_folder(real_path(opt_.source), src0_, opt_.previous.empty() ? fs::path() : real_path(opt_.previous));
}

void Workspace::build_and_install() {
  copy_source();
  write_file(build0_ / ".cmake/api/v1/query/codemodel-v2", "");  // see library_sources()
  std::vector<std::string> args{"cmake", "-S", src0_.generic_string(), "-B", build0_.generic_string()};
  for (auto& a : library_args(opt_)) args.push_back(std::move(a));
  // Last, so nothing above can point the install at a real folder, and so that
  // export(PACKAGE) does not write to ~/.cmake.
  args.push_back("-DCMAKE_INSTALL_PREFIX=" + prefix0_.generic_string());
  args.push_back("-DCMAKE_EXPORT_NO_PACKAGE_REGISTRY=ON");
  args.push_back("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON");
  const Variable for_inner_projects("CMAKE_EXPORT_COMPILE_COMMANDS", "ON");

  // Once only. Some install bugs disappear when CMake runs a second time,
  // because the first run left the missing value in the cache.
  step(opt_, "configuring the library");
  if (auto r = run(args, root_, opt_.timeout); !r.ok())
    throw CheckStopped("the library does not configure" + pretty(reason(r)));

  step(opt_, "building the library");
  // Only for these generators. With the others, --install --config Release
  // leaves out files of a library that is built as Debug.
  std::vector<std::string> which;
  if (several_configs(build0_)) which = {"--config", config()};
  args = {"cmake", "--build", build0_.generic_string(), "--parallel", parallel_jobs(opt_)};
  args.insert(args.end(), which.begin(), which.end());
  if (auto r = run(args, root_, opt_.timeout); !r.ok())
    throw CheckStopped("the library does not build" + pretty(reason(r)));

  for (const auto& p : list_files(build0_))
    if (const fs::path dir = p.parent_path(); p.filename() == "CMakeCache.txt" && dir != build0_ && is_file(dir / "compile_commands.json") &&
                                              is_inside(cache_value(dir, "CMAKE_HOME_DIRECTORY"), src0_))
      inner_.push_back(dir.lexically_relative(build0_));

  if (auto bad = outside_destinations(build0_, prefix0_); !bad.empty())
    throw CheckStopped("nothing was installed, because an install rule writes outside the install prefix, or to a place "
                       "that is only known while it runs, or changes that prefix for the other rules:\n  " +
                       pretty(join(bad, "\n  ")));

  left_out_ = left_out_components(build0_);
  step(opt_, "installing the library");
  // --prefix again, in case the project sets CMAKE_INSTALL_PREFIX itself.
  args = {"cmake", "--install", build0_.generic_string(), "--prefix", prefix0_.generic_string()};
  args.insert(args.end(), which.begin(), which.end());
  if (auto r = run(args, root_, opt_.timeout); !r.ok())
    throw CheckStopped("the library does not install" + pretty(reason(r)));

  if (list_files(prefix0_).empty()) {
    std::string why = "the install step wrote no files";
    if (auto off = disabled_install_options(build0_); !off.empty())
      why += ". These options are off: " + join(off, ", ") + ". Pass one after --, for example -- -D" + off[0] + "=ON";
    if (!left_out_.empty()) why += ". " + left_out_text(left_out_);
    else if (why.back() != 'N') why += ". If others only add the source to their project, use --subproject-only";
    throw CheckStopped(why);
  }
}

void Workspace::arrange(Layout layout) {
  if (!own_ || layout == layout_) return;
  auto put = [](const fs::path& from, const fs::path& to) {
    if (!fs::exists(from) || fs::exists(to)) return;
    fs::create_directories(to.parent_path());
    // A virus scanner can hold a new file open for a moment on Windows.
    std::error_code ec;
    for (int i = 0; i < 20; ++i) {
      fs::rename(from, to, ec);
      if (!ec) return;
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    throw CheckStopped("cannot move " + from.string() + ": " + ec.message());
  };
  if (layout == Layout::AuthorTree) {
    put(hidden_ / "src", src0_);
    put(hidden_ / "build", build0_);
  } else {
    put(src0_, hidden_ / "src");
    put(build0_, hidden_ / "build");
  }
  if (layout == Layout::Moved)
    put(prefix0_, moved_);
  else
    put(moved_, prefix0_);
  layout_ = layout;
}

std::string Workspace::config() const {
  const std::string type = build_type(opt_);
  return type.empty() ? "Release" : type;
}
bool Workspace::in_prefix(const fs::path& p) const {
  if (is_inside(p, prefix())) return true;
  std::error_code ec;
  return !own_ && p.is_absolute() && fs::exists(p, ec) && is_inside(real_path(p), prefix());
}
fs::path Workspace::prefix() const { return own_ && layout_ == Layout::Moved ? moved_ : prefix0_; }
fs::path Workspace::source_now() const { return layout_ == Layout::AuthorTree ? src0_ : hidden_ / "src"; }
fs::path Workspace::build_now() const { return layout_ == Layout::AuthorTree ? build0_ : hidden_ / "build"; }

std::string Workspace::pretty(std::string s) const {
  for (const auto& [from, to] : {std::pair{prefix0_, "<prefix>"}, {moved_, "<prefix>"}, {src0_, "<source>"},
                                 {hidden_ / "src", "<source>"}, {build0_, "<build>"}, {hidden_ / "build", "<build>"},
                                 {root_, "<work>"}}) {
    s = replace_all(std::move(s), from.generic_string(), to);
    s = replace_all(std::move(s), fs::path(from).make_preferred().string(), to);  // MSVC writes backslashes
  }
  return s;
}
