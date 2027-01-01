// SPDX-License-Identifier: GPL-3.0-or-later
#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>

#include "check.h"
#include "cmake_files.h"

namespace {

constexpr std::string_view kUsage = R"(usage: rsconsumer check SOURCE_DIR [options] [-- CMAKE_ARGS...]
       rsconsumer check --prefix INSTALLED_DIR [options] [-- CMAKE_ARGS...]

Installs a CMake library in a temporary folder, moves it, and builds small
projects that use it the way a stranger would.

options:
  --prefix DIR          check an existing install, without moving it. DIR is
                        the folder above lib and include
  --package NAME        check only this package (can be repeated)
  --components A,B      components to ask for in find_package
  --shared-and-static   check two builds, BUILD_SHARED_LIBS off and on
  --subproject          also add the source to another project, as
                        add_subdirectory and FetchContent do
  --subproject-only     only that, for a library that installs nothing
  --pkg-config          also use the installed .pc files, as programs do that
                        find the library with pkg-config
  --pkg-config-only     only that, for a library without a CMake package
  --previous DIR        also compare with an older version and show what its
                        consumers lose. DIR has its source, or is the folder
                        above lib and include if it is installed
  --previous-only       only that comparison
  --json FILE           also write the result as JSON (can be repeated)
  --annotations         also print GitHub Actions annotations
  --headers             also compile every public header alone (noisy)
  --allow-fixed-prefix  a package that breaks when moved is a note, not a finding
  -G NAME               CMake generator: Makefiles, Ninja, Ninja Multi-Config
                        or Visual Studio
  --jobs N              parallel build jobs for the library
  --timeout SECONDS     time limit for each step of the library build (1800)
  --keep                keep the temporary folder
  --quiet               no progress messages
  --version
  --help

CMAKE_ARGS go to the library. The consumers get the settings for the compiler,
the toolchain, the system and the build type, CMAKE_PREFIX_PATH, *_ROOT, *_DIR,
and the variables that the toolchain file mentions.

exit code: 0 nothing found, 1 findings, 2 no result
)";

[[noreturn]] void bad_usage(const std::string& why) {
  std::cerr << "rsconsumer: " << why << "\nTry rsconsumer --help\n";
  std::exit(2);
}

int number(const std::string& flag, const std::string& s) {
  int n = 0;
  auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
  if (ec != std::errc() || end != s.data() + s.size() || n < 1) bad_usage(flag + " needs a positive number");
  return n;
}

// A file of the user that only has the same name is never replaced.
bool replaceable(const fs::path& file) {
  std::error_code ec;
  const auto status = fs::status(file, ec);
  if (!fs::exists(status)) return true;
  if (fs::is_directory(status)) return false;
  if (!fs::is_regular_file(status)) return true;  // such as /dev/stdout
  constexpr std::string_view start = "{\n  \"rsconsumer\": \"";  // see print_json()
  std::ifstream in(file, std::ios::binary);
  std::string text(start.size(), '\0');
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  return text == start || (in.gcount() == 0 && fs::file_size(file, ec) == 0 && !ec);
}

struct Output {
  std::vector<std::string> json;
  bool annotations = false;
};

// Writes the arguments one way: "-D X=1" as "-DX=1" and --toolchain as a
// variable. The consumers are in other folders, so they need the full path of
// the toolchain file. Without a source folder it starts in the current one.
std::vector<std::string> plain_cmake_args(const std::vector<std::string>& args, const fs::path& source) {
  constexpr std::string_view chain = "-DCMAKE_TOOLCHAIN_FILE";
  std::vector<std::string> out;
  for (size_t i = 0; i < args.size(); ++i) {
    std::string a = args[i];
    const bool more = i + 1 < args.size();
    if (more && (a == "-D" || a == "-A" || a == "-T"))
      a += args[++i];
    else if (more && a == "--toolchain")
      a = std::string(chain) + "=" + fs::absolute(args[++i]).generic_string();
    else if (a.starts_with("--toolchain="))
      a = std::string(chain) + "=" + fs::absolute(a.substr(12)).generic_string();
    if (const size_t eq = a.find('='); eq != a.npos && (a.starts_with(std::string(chain) + "=") || a.starts_with(std::string(chain) + ":")))
      if (const fs::path file = source / a.substr(eq + 1); is_file(file))
        a = std::string(chain) + "=" + fs::absolute(file).generic_string();
    out.push_back(std::move(a));
  }
  return out;
}

Options parse(const std::vector<std::string>& args, Output& output) {
  Options o;
  bool previous_only = false;
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto value = [&]() -> const std::string& {
      if (i + 1 >= args.size()) bad_usage(a + " needs a value");
      return args[++i];
    };
    if (a == "--") {
      o.cmake_args.assign(args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
      break;
    } else if (a == "--prefix") {
      o.prefix = value();
    } else if (a == "--package") {
      o.packages.push_back(value());
    } else if (a == "--components") {
      o.components = shell_split(replace_all(value(), ",", " "));
    } else if (a == "--shared-and-static") {
      o.shared_and_static = true;
    } else if (a == "--subproject" || a == "--subproject-only") {
      o.subproject = true;
      if (a == "--subproject-only") o.installed = false;
    } else if (a == "--pkg-config" || a == "--pkg-config-only") {
      o.pkg_config = true;
      if (a == "--pkg-config-only") o.installed = false;
    } else if (a == "--previous") {
      o.previous = value();
    } else if (a == "--previous-only") {
      previous_only = true;
    } else if (a == "--json") {
      output.json.push_back(fs::absolute(value()).generic_string());
      if (!replaceable(output.json.back())) bad_usage(output.json.back() + " is there already and was not written by rsconsumer, so it is not replaced");
    } else if (a == "--annotations") {
      output.annotations = true;
    } else if (a == "--headers") {
      o.headers = true;
    } else if (a == "--allow-fixed-prefix") {
      o.allow_fixed_prefix = true;
    } else if (a == "-G") {
      o.generator = value();
    } else if (a == "--jobs") {
      o.jobs = number(a, value());
    } else if (a == "--timeout") {
      o.timeout = number(a, value());
    } else if (a == "--keep") {
      o.keep = true;
    } else if (a == "--quiet") {
      o.quiet = true;
    } else if (a.starts_with("-")) {
      bad_usage("unknown option " + a);
    } else if (o.source.empty()) {
      o.source = a;
    } else {
      bad_usage("more than one source folder");
    }
  }
  if (o.source.empty() == o.prefix.empty()) bad_usage("give a source folder or --prefix, not both");
  const fs::path& dir = o.source.empty() ? o.prefix : o.source;
  if (!fs::is_directory(dir)) bad_usage(dir.generic_string() + " is not a folder");
  if (!o.generator.empty() && !contains(o.generator, "Makefiles") && o.generator != "Ninja" && o.generator != "Ninja Multi-Config" &&
      !o.generator.starts_with("Visual Studio "))
    bad_usage("only the Makefiles, Ninja and Visual Studio generators are supported");
  o.cmake_args = plain_cmake_args(o.cmake_args, o.source);
  for (const auto& a : o.cmake_args)
    for (std::string_view no : {"-S", "-B", "-G", "--preset", "--install-prefix", "-DCMAKE_INSTALL_PREFIX", "-DCMAKE_STAGING_PREFIX"})
      if (a.starts_with(no)) bad_usage(a + " cannot be passed on, rsconsumer chooses the folders and -G goes before --");
  if (o.subproject && !o.prefix.empty()) bad_usage("--subproject needs the source");
  if (previous_only) {
    if (o.previous.empty()) bad_usage("--previous-only needs --previous");
    o.installed = false;
  }
  if (!o.previous.empty()) {
    if (!fs::is_directory(o.previous)) bad_usage(o.previous.generic_string() + " is not a folder");
    if (!is_file(o.previous / "CMakeLists.txt") && package_configs(o.previous).empty())
      bad_usage(o.previous.generic_string() + " has neither a CMakeLists.txt nor an installed CMake package");
  }
  if (!o.installed && (o.shared_and_static || o.headers || (o.allow_fixed_prefix && !o.pkg_config) || (o.previous.empty() && ((!o.packages.empty() && !o.pkg_config) || !o.components.empty()))))
    bad_usage(previous_only  ? "--shared-and-static, --headers and --allow-fixed-prefix are not about the comparison, and --previous-only does nothing else"
              : o.pkg_config ? "--shared-and-static, --headers and --components are about the CMake package, and --pkg-config-only leaves that out"
                             : "--shared-and-static, --headers, --allow-fixed-prefix, --package and --components are about the installed library, --subproject-only does not install it");
  if (o.shared_and_static) {
    if (!o.prefix.empty()) bad_usage("--shared-and-static needs the source");
    for (const auto& a : o.cmake_args)
      if (a.starts_with("-DBUILD_SHARED_LIBS")) bad_usage("--shared-and-static sets BUILD_SHARED_LIBS itself");
  }
  for (const auto& p : o.packages)
    if (p.find_first_of("\"$;()\\ \n") != p.npos) bad_usage("not a package name: " + p);
  return o;
}

}  // namespace

int main(int argc, char** argv) {
  open_standard_streams();
  std::vector<std::string> args(argv + 1, argv + argc);
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    std::cout << kUsage;
    return args.empty() ? 2 : 0;
  }
  if (args[0] == "--version") {
    std::cout << "rsconsumer " RSCONSUMER_VERSION "\n";
    return 0;
  }
  if (args[0] != "check") bad_usage("unknown command " + args[0]);
  for (const auto& a : args) {
    if (a == "--") break;
    if (a == "--help") {
      std::cout << kUsage;
      return 0;
    }
  }

  install_signal_handlers();
  try {
    Output output;
    Options opt = parse(args, output);
    auto reports = check(opt);
    std::ostringstream text;
    for (const auto& r : reports) {
      if (!r.stopped.empty() && r.build.empty())
        std::cerr << printable("rsconsumer: " + r.stopped + "\n");
      else
        print_report(text, r);
    }
    std::cout << printable(text.str());
    std::cout.flush();
    if (interrupted()) return 130;
    if (output.annotations) print_annotations(std::cout, reports);
    if (!output.json.empty()) {
      std::ostringstream s;
      print_json(s, reports);
      for (const auto& file : output.json) {
        if (!replaceable(file)) throw std::runtime_error(file + " was written by something else in the meantime, so it is not replaced");
        write_file(file, s.str());
      }
    }
    return exit_code(reports);
  } catch (const std::exception& e) {
    std::cerr << printable("rsconsumer: " + std::string(e.what()) + "\n");
    return interrupted() ? 130 : 2;
  }
}
