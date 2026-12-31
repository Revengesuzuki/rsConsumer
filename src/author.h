// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <stdexcept>

#include "run.h"

// Something stopped the check before it could give a result. Exit code 2.
struct CheckStopped : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Options {
  fs::path source;                      // empty when prefix is given
  fs::path prefix;                      // an existing install, never written to
  std::vector<std::string> cmake_args;  // for the library's configure step
  std::vector<std::string> packages;    // only these, empty means all
  std::vector<std::string> components;
  std::string generator;
  bool allow_fixed_prefix = false;
  bool headers = false;
  bool shared_and_static = false;
  bool subproject = false;       // also add the source to another project
  fs::path previous;             // source or install of the version to compare with
  bool pkg_config = false;       // also use the installed .pc files
  bool installed = true;         // false if only the last three are wanted
  bool keep = false;
  bool quiet = false;
  int jobs = 0;
  int timeout = 1800;  // seconds, for one step
};

// The part of the log that explains a failure.
std::string reason(const RunResult& r);

// "component dev" or "components dev, tools", with what cmake --install does.
std::string left_out_text(const std::map<std::string, std::vector<std::string>>& components);

// The value of -DCMAKE_BUILD_TYPE, or Release. It can be empty.
std::string build_type(const Options& opt);

// The arguments for CMake that every build of the library gets, without folders.
std::vector<std::string> library_args(const Options& opt);
// How many files are compiled at the same time.
std::string parallel_jobs(const Options& opt);
// Links stay links, and what is neither a file nor a folder is left out.
// The folder without is left out if it is below.
void copy_folder(const fs::path& from, const fs::path& to, const fs::path& without = {});
// A progress message, unless the user wants none.
void step(const Options& opt, std::string_view what);

// The temporary copy of the author's machine: source, build tree and prefix.
// The source folder the user gave is only read.
class Workspace {
 public:
  Workspace(const Options& opt);
  ~Workspace();
  Workspace(const Workspace&) = delete;
  Workspace& operator=(const Workspace&) = delete;

  // Only copies the source.
  void copy_source();
  // Copies, configures once, builds and installs.
  void build_and_install();

  enum class Layout {
    Moved,       // prefix moved, source and build out of reach
    OldPrefix,   // prefix where it was configured, source and build out of reach
    AuthorTree,  // everything back where it was
  };
  void arrange(Layout layout);

  fs::path root() const { return root_; }
  fs::path prefix() const;                                   // where it is now
  bool in_prefix(const fs::path& p) const;                   // also if a link leads there
  fs::path original_prefix() const { return prefix0_; }
  fs::path source() const { return src0_; }                  // the path the author used
  fs::path build() const { return build0_; }
  fs::path source_now() const;
  fs::path build_now() const;
  bool own_prefix() const { return own_; }
  // Components that were not installed, see left_out_components().
  const std::map<std::string, std::vector<std::string>>& left_out() const { return left_out_; }
  // What Visual Studio and other generators with several configurations build.
  std::string config() const;
  // Build folders of the library's own projects inside of build(), as paths below
  // it. ExternalProject makes such folders.
  const std::vector<fs::path>& inner_builds() const { return inner_; }

  // Shortens paths inside the workspace for output.
  std::string pretty(std::string s) const;

 private:
  void forget_registration() const;

  const Options& opt_;
  std::string old_temp_[3];
  std::vector<fs::path> had_registry_;  // folders of CMake's package registry that were there before
  bool own_ = false;  // false when checking a prefix the user already has
  fs::path root_, src0_, build0_, prefix0_, moved_, hidden_;
  Layout layout_ = Layout::AuthorTree;
  std::map<std::string, std::vector<std::string>> left_out_;
  std::vector<fs::path> inner_;
};
