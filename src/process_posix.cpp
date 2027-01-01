// SPDX-License-Identifier: GPL-3.0-or-later
#include "run.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

const char* const kNullDevice = "/dev/null";

fs::path make_temp_folder(const fs::path& parent) {
  std::string pattern = (parent / "rsconsumer-XXXXXX").string();
  if (!mkdtemp(pattern.data())) throw std::runtime_error("cannot create a folder in " + parent.string());
  return pattern;
}

bool remove_folder(const fs::path& folder) {
  std::error_code ec;
  fs::remove_all(folder, ec);
  if (!ec) return true;
  // Files cannot be removed from a folder without write permission.
  std::vector<fs::path> todo{folder};
  while (!todo.empty()) {
    const fs::path dir = std::move(todo.back());
    todo.pop_back();
    std::error_code ignored;
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ignored);
    for (fs::directory_iterator it(dir, ignored), end; !ignored && it != end; it.increment(ignored))
      if (std::error_code type; it->symlink_status(type).type() == fs::file_type::directory) todo.push_back(it->path());
  }
  fs::remove_all(folder, ec);
  return !ec;
}

fs::path real_path(const fs::path& p) { return fs::canonical(p); }

void set_env(const char* name, const std::string& value) {
  if (value.empty())
    unsetenv(name);
  else
    setenv(name, value.c_str(), 1);
}

void open_standard_streams() {
  for (int fd = 0; fd < 3; ++fd)
    if (fcntl(fd, F_GETFD) == -1 && open("/dev/null", O_RDWR) != fd) return;
}

namespace {

volatile std::sig_atomic_t g_signal = 0;

void on_signal(int sig) { g_signal = sig; }
void on_closed_pipe(int) {}

// These variables would send the install elsewhere, turn it into symlinks, or
// change the messages we read.
bool drop_variable(std::string_view entry) {
  for (std::string_view name :
       {"DESTDIR=", "CMAKE_INSTALL_MODE=", "CLICOLOR_FORCE=", "CMAKE_COLOR_DIAGNOSTICS=", "LC_ALL=",
        "LANGUAGE=", "GCC_COLORS=", "MAKEFLAGS=", "MAKELEVEL=", "MFLAGS=", "VERBOSE="})
    if (entry.starts_with(name)) return true;
  return false;
}

}  // namespace

void install_signal_handlers() {
  struct sigaction sa {};
  sa.sa_handler = on_signal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGHUP, &sa, nullptr);
  // With "rsconsumer ... | head" the end of head must not leave the temporary
  // folder behind. A handler, because children would inherit SIG_IGN.
  sa.sa_handler = on_closed_pipe;
  sigaction(SIGPIPE, &sa, nullptr);
}

bool interrupted() { return g_signal != 0; }

RunResult run(const std::vector<std::string>& args, const fs::path& cwd, int timeout_seconds) {
  RunResult result;
  if (interrupted()) return result;

  std::vector<char*> argv;
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);

  std::vector<std::string> env_store;
  for (char** e = environ; *e; ++e)
    if (!drop_variable(*e)) env_store.emplace_back(*e);
  env_store.emplace_back("LC_ALL=C");
  std::vector<char*> envp;
  for (auto& e : env_store) envp.push_back(e.data());
  envp.push_back(nullptr);

  // execvp would also take a program from the folder that it starts in, if PATH
  // has an empty or a relative entry.
  std::string program = contains(args[0], "/") ? args[0] : "";
  if (program.empty()) {
    const char* set = std::getenv("PATH");
    const std::string path = set ? set : "/usr/local/bin:/usr/bin:/bin";
    for (size_t from = 0; program.empty() && from <= path.size();) {
      const size_t end = std::min(path.find(':', from), path.size());
      const std::string file = path.substr(from, end - from) + "/" + args[0];
      if (file[0] == '/' && is_file(file) && access(file.c_str(), X_OK) == 0) program = file;
      from = end + 1;
    }
  }

  int fds[2];
  if (pipe(fds) != 0) throw std::runtime_error("pipe failed");
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);

  pid_t pid = fork();
  if (pid < 0) throw std::runtime_error("fork failed");
  if (pid == 0) {
    setpgid(0, 0);
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0) dup2(null, 0);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    if (chdir(cwd.c_str()) != 0) _exit(126);
    environ = envp.data();
    if (!program.empty()) execv(program.c_str(), argv.data());
    const char* why = std::strerror(program.empty() ? ENOENT : errno);
    (void)!write(2, why, std::strlen(why));
    _exit(127);
  }
  setpgid(pid, pid);
  close(fds[1]);

  using clock = std::chrono::steady_clock;
  const auto deadline = clock::now() + std::chrono::seconds(timeout_seconds);
  bool open_pipe = true, exited = false;
  int status = 0;
  while (!exited) {
    if (interrupted() || clock::now() > deadline) {
      result.timed_out = !interrupted();
      kill(-pid, SIGKILL);
      waitpid(pid, &status, 0);
      break;
    }
    if (open_pipe) {
      pollfd p{fds[0], POLLIN, 0};
      if (poll(&p, 1, 100) > 0) {
        char buf[65536];
        ssize_t n = read(fds[0], buf, sizeof buf);
        if (n > 0)
          add_output(result.output, buf, static_cast<size_t>(n));
        else if (n == 0 || errno != EINTR)
          open_pipe = false;
        continue;
      }
    } else {
      usleep(2000);
    }
    exited = waitpid(pid, &status, WNOHANG) == pid;
  }
  if (exited) {
    // Pick up what was written just before the exit. A background child may
    // still hold the pipe, so do not wait for it to close.
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    char buf[65536];
    ssize_t n;
    while (open_pipe && (n = read(fds[0], buf, sizeof buf)) > 0)
      add_output(result.output, buf, static_cast<size_t>(n));
    kill(-pid, SIGKILL);
    result.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  }
  close(fds[0]);
  return result;
}
