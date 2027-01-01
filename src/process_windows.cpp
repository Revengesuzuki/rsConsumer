// SPDX-License-Identifier: GPL-3.0-or-later
#include "run.h"

#include <algorithm>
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

// CreateProcess would first look in the folder of rsconsumer and in the current
// one, which is often the library that is checked.
std::wstring in_path(const std::wstring& name) {
  std::wstring path(32768, L'\0');
  path.resize(GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size())));
  for (size_t from = 0; from < path.size();) {
    const size_t end = std::min(path.find(L';', from), path.size());
    std::wstring dir = path.substr(from, end - from);
    std::erase(dir, L'"');
    from = end + 1;
    if (!fs::path(dir).is_absolute()) continue;
    for (const wchar_t* ending : {L".exe", L".com", L""})
      if (const fs::path file = fs::path(dir) / (name + ending); (*ending || file.has_extension()) && is_file(file)) return file.wstring();
  }
  return {};
}

// Links and junctions are removed, and what they lead to is left alone.
// std::filesystem of MinGW does not know them.
bool remove_entry(const std::wstring& path, DWORD attributes) {
  if (attributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
  if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(path.c_str());
  if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    std::vector<std::pair<std::wstring, DWORD>> entries;
    WIN32_FIND_DATAW data{};
    if (const HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &data); find != INVALID_HANDLE_VALUE) {
      do {
        const std::wstring name = data.cFileName;
        if (name != L"." && name != L"..") entries.emplace_back(path + L"\\" + name, data.dwFileAttributes);
      } while (FindNextFileW(find, &data));
      FindClose(find);
    }
    for (const auto& [entry, kind] : entries) remove_entry(entry, kind);
  }
  return RemoveDirectoryW(path.c_str());
}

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

bool remove_folder(const fs::path& folder) {
  // With this start a path can be longer than 260 characters.
  std::wstring path = fs::path(folder).make_preferred().wstring();
  if (!path.starts_with(L"\\\\")) path = L"\\\\?\\" + path;
  for (int i = 0; i < 20; ++i) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || remove_entry(path, attributes)) return true;
    // A virus scanner can hold a new file open for a moment.
    Sleep(250);
  }
  return false;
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

void open_standard_streams() {}  // files do not take their place here

namespace {

// Everything in a key. The values are their names and, for text, what is in them.
struct KeyContent {
  std::vector<std::wstring> keys;
  std::vector<std::pair<std::wstring, std::wstring>> values;
};

bool read_key(const std::wstring& name, KeyContent& out) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
  std::wstring text(16384, L'\0');
  for (DWORD i = 0;; ++i) {
    DWORD size = static_cast<DWORD>(text.size());
    if (RegEnumKeyExW(key, i, text.data(), &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    out.keys.push_back(text.substr(0, size));
  }
  std::vector<wchar_t> data(32768);
  for (DWORD i = 0;; ++i) {
    DWORD size = static_cast<DWORD>(text.size()), type = 0, bytes = static_cast<DWORD>((data.size() - 1) * sizeof(wchar_t));
    const LSTATUS status = RegEnumValueW(key, i, text.data(), &size, nullptr, &type, reinterpret_cast<BYTE*>(data.data()), &bytes);
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA) break;
    const bool known = status == ERROR_SUCCESS && type == REG_SZ;
    if (known) data[bytes / sizeof(wchar_t)] = L'\0';
    out.values.emplace_back(text.substr(0, size), known ? std::wstring(data.data()) : std::wstring());
  }
  RegCloseKey(key);
  return true;
}

const std::wstring kPackages = L"Software\\Kitware\\CMake\\Packages";

}  // namespace

std::vector<fs::path> package_registry_keys() {
  std::vector<fs::path> out;
  KeyContent content;
  for (const std::wstring& name : {std::wstring(L"Software\\Kitware"), std::wstring(L"Software\\Kitware\\CMake"), kPackages}) {
    content = {};
    if (!read_key(name, content)) return out;
    out.emplace_back(name);
  }
  for (const auto& k : content.keys) out.emplace_back(kPackages + L"\\" + k);
  return out;
}

void forget_packages(const fs::path& root, const std::vector<fs::path>& had) {
  const auto keys = package_registry_keys();
  const fs::path ours = lower(root.generic_string());
  for (size_t i = 3; i < keys.size(); ++i) {
    KeyContent content;
    HKEY key = nullptr;
    if (!read_key(keys[i].wstring(), content) || RegOpenKeyExW(HKEY_CURRENT_USER, keys[i].c_str(), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) continue;
    for (const auto& [name, folder] : content.values)
      if (fs::path(folder).is_absolute() && is_inside(lower(fs::path(folder).generic_string()), ours)) RegDeleteValueW(key, name.c_str());
    RegCloseKey(key);
  }
  for (auto k = keys.rbegin(); k != keys.rend(); ++k) {
    KeyContent content;
    if (std::find(had.begin(), had.end(), *k) == had.end() && read_key(k->wstring(), content) && content.keys.empty() && content.values.empty())
      RegDeleteKeyW(HKEY_CURRENT_USER, k->c_str());
  }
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

  // A name with a folder is taken as it is.
  std::wstring program;
  if (args[0].find_first_of("/\\:") == std::string::npos) {
    program = in_path(wide(args[0]));
    if (program.empty()) {
      result.code = 127;
      result.output = args[0] + " is not in PATH";
      return result;
    }
  }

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
  if (!CreateProcessW(program.empty() ? nullptr : program.c_str(), line.data(), nullptr, nullptr, TRUE,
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
    while (ReadFile(read_end.h, buf, sizeof buf, &n, nullptr) && n) add_output(result.output, buf, n);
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
