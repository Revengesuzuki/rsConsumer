// SPDX-License-Identifier: GPL-3.0-or-later
#include "run.h"

#include <atomic>
#include <chrono>
#include <random>
#include <stdexcept>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

const char* const kNullDevice = "NUL";

namespace {

std::atomic<bool> g_interrupted{false};

BOOL WINAPI on_ctrl(DWORD) {
  g_interrupted = true;
  return TRUE;
}

// Quotes one argument the way the C runtime of the child splits it again.
std::wstring quoted(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\"") == a.npos) return a;
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : a) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, L'\\');
  return out + L"\"";
}

std::wstring wide(const std::string& s) { return fs::path(s).wstring(); }

struct Handle {
  HANDLE h = nullptr;
  ~Handle() { close(); }
  void close() {
    if (h) CloseHandle(h);
    h = nullptr;
  }
};

}  // namespace

void install_signal_handlers() { SetConsoleCtrlHandler(on_ctrl, TRUE); }
bool interrupted() { return g_interrupted; }

fs::path make_temp_folder(const fs::path& parent) {
  std::random_device random;
  for (int i = 0; i < 50; ++i) {
    fs::path p = parent / ("rsconsumer-" + std::to_string(random()));
    std::error_code ec;
    if (fs::create_directory(p, ec)) return p;
  }
  throw std::runtime_error("cannot create a folder in " + parent.string());
}

fs::path real_path(const fs::path& p) {
  const fs::path plain = fs::canonical(p);
  Handle file;
  file.h = CreateFileW(plain.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (file.h == INVALID_HANDLE_VALUE) {
    file.h = nullptr;
    return plain;
  }
  std::wstring name(32768, L'\0');
  const DWORD n = GetFinalPathNameByHandleW(file.h, name.data(), static_cast<DWORD>(name.size()), 0);
  if (n == 0 || n >= name.size()) return plain;
  name.resize(n);
  if (name.starts_with(L"\\\\?\\UNC\\")) return L"\\\\" + name.substr(8);
  if (name.starts_with(L"\\\\?\\")) name.erase(0, 4);
  return name;
}

void set_env(const char* name, const std::string& value) {
  SetEnvironmentVariableA(name, value.empty() ? nullptr : value.c_str());
}

RunResult run(const std::vector<std::string>& args, const fs::path& cwd, int timeout_seconds) {
  RunResult result;
  if (interrupted()) return result;
  // The same variables that the POSIX version drops.
  for (const char* name : {"DESTDIR", "CMAKE_INSTALL_MODE", "CLICOLOR_FORCE", "CMAKE_COLOR_DIAGNOSTICS", "MAKEFLAGS"})
    set_env(name, "");
  set_env("VSLANG", "1033");  // English messages from MSVC
  set_env("LC_ALL", "C");

  std::wstring line;
  for (const auto& a : args) line += (line.empty() ? L"" : L" ") + quoted(wide(a));

  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  Handle read_end, write_end, null, job;
  if (!CreatePipe(&read_end.h, &write_end.h, &inherit, 0)) throw std::runtime_error("CreatePipe failed");
  SetHandleInformation(read_end.h, HANDLE_FLAG_INHERIT, 0);
  null.h = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

  // Everything the program starts is in the job and ends with it.
  job.h = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits);

  STARTUPINFOW start{};
  start.cb = sizeof start;
  start.dwFlags = STARTF_USESTDHANDLES;
  start.hStdInput = null.h;
  start.hStdOutput = write_end.h;
  start.hStdError = write_end.h;
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                      CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, nullptr, cwd.wstring().c_str(),
                      &start, &info)) {
    result.code = 127;
    result.output = args[0] + " cannot be started";
    return result;
  }
  Handle process{info.hProcess}, thread{info.hThread};
  AssignProcessToJobObject(job.h, process.h);
  ResumeThread(thread.h);
  write_end.close();

  std::thread reader([&] {
    char buf[65536];
    DWORD n = 0;
    while (ReadFile(read_end.h, buf, sizeof buf, &n, nullptr) && n) result.output.append(buf, n);
  });
  using clock = std::chrono::steady_clock;
  const auto deadline = clock::now() + std::chrono::seconds(timeout_seconds);
  bool exited = false;
  while (!(exited = WaitForSingleObject(process.h, 100) == WAIT_OBJECT_0))
    if (interrupted() || clock::now() > deadline) break;
  if (exited) {
    DWORD code = 0;
    GetExitCodeProcess(process.h, &code);
    result.code = static_cast<int>(code);
  } else {
    result.timed_out = !interrupted();
  }
  TerminateJobObject(job.h, 1);  // also ends children that still hold the pipe
  reader.join();
  // Programs without UTF-8 write in the code page of the system.
  result.output = valid_utf8(result.output);
  return result;
}
