// SPDX-License-Identifier: GPL-3.0-or-later
#include "process.h"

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

namespace {

volatile std::sig_atomic_t g_signal = 0;

void on_signal(int sig) { g_signal = sig; }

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

  int fds[2];
  if (pipe2(fds, O_CLOEXEC) != 0) throw std::runtime_error("pipe failed");

  pid_t pid = fork();
  if (pid < 0) throw std::runtime_error("fork failed");
  if (pid == 0) {
    setpgid(0, 0);
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0) dup2(null, 0);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    if (chdir(cwd.c_str()) != 0) _exit(126);
    execvpe(argv[0], argv.data(), envp.data());
    const char* why = std::strerror(errno);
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
          result.output.append(buf, static_cast<size_t>(n));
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
      result.output.append(buf, static_cast<size_t>(n));
    kill(-pid, SIGKILL);
    result.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  }
  close(fds[0]);
  return result;
}
