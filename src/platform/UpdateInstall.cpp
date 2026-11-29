// Windows and Linux body of platform/UpdateInstall.h. macOS lives in
// UpdateInstallApple.mm because it swaps an app bundle.

#include "platform/UpdateInstall.h"

#include "platform/Paths.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

fs::path currentExe() {
  std::wstring buffer(MAX_PATH * 4, L'\0');
  const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), (DWORD)buffer.size());
  if (count == 0 || count >= buffer.size()) return {};
  buffer.resize(count);
  return fs::path(buffer);
}

}  // namespace

std::string updateInstallBlocker() {
  const fs::path exe = currentExe();
  if (exe.empty()) return "The location of the running executable could not be found.";
  const fs::path probe = exe.parent_path() / L".ofxhost-write-test";
  std::ofstream file(probe, std::ios::binary | std::ios::trunc);
  if (!file) return "The folder that holds OfxHost is not writable. Move OfxHost to a writable folder, or install the release from the release page.";
  file.close();
  std::error_code ec;
  fs::remove(probe, ec);
  return {};
}

UpdateInstallResult installUpdate(const std::string &packagePath) {
  const fs::path exe = currentExe();
  if (exe.empty()) return {false, "The location of the running executable could not be found."};

  // A running executable cannot be deleted, but it can be renamed. The new file
  // takes its place, and cleanupPreviousUpdate() removes the old one next start.
  fs::path previous = exe;
  previous += L".old";
  std::error_code ec;
  fs::remove(previous, ec);
  if (!MoveFileW(exe.c_str(), previous.c_str()))
    return {false, "The running executable could not be moved aside."};
  if (!CopyFileW(fs::path(packagePath).c_str(), exe.c_str(), FALSE)) {
    MoveFileW(previous.c_str(), exe.c_str());
    return {false, "The new executable could not be copied into place."};
  }
  return {true, {}};
}

void cleanupPreviousUpdate() {
  const fs::path exe = currentExe();
  if (exe.empty()) return;
  fs::path previous = exe;
  previous += L".old";
  std::error_code ec;
  fs::remove(previous, ec);
}

bool relaunchApplication() {
  const fs::path exe = currentExe();
  if (exe.empty()) return false;
  std::wstring command = L"\"" + exe.wstring() + L"\"";
  std::wstring directory = exe.parent_path().wstring();
  STARTUPINFOW startup{};
  startup.cb = sizeof startup;
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, directory.c_str(), &startup,
                      &process))
    return false;
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

#elif !defined(__APPLE__)

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string>

namespace {

// The AppImage runtime exports the path of the file it is running from.
std::string appImagePath() {
  const char *path = std::getenv("APPIMAGE");
  if (!path || !path[0]) return {};
  return path;
}

}  // namespace

std::string updateInstallBlocker() {
  const std::string path = appImagePath();
  if (path.empty()) return "Only the AppImage can update itself. Download the release from the release page instead.";
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return "The AppImage file could not be found.";
  if (access(path.c_str(), W_OK) != 0) return "The AppImage is not writable. Move it to a writable folder, or install the release from the release page.";
  return {};
}

UpdateInstallResult installUpdate(const std::string &packagePath) {
  const std::string path = appImagePath();
  if (path.empty()) return {false, "Only the AppImage can update itself."};

  fs::path current(path);
  fs::path staged = current;
  staged += ".new";
  std::error_code ec;
  fs::copy_file(packagePath, staged, fs::copy_options::overwrite_existing, ec);
  if (ec) return {false, "The new AppImage could not be written next to the old one."};
  fs::permissions(staged, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                  fs::perm_options::add, ec);
  ec.clear();
  // The running AppImage stays mapped, so replacing the file on disk is safe.
  fs::rename(staged, current, ec);
  if (ec) {
    fs::remove(staged, ec);
    return {false, "The new AppImage could not replace the old one."};
  }
  return {true, {}};
}

void cleanupPreviousUpdate() {
  fs::path staged = appImagePath();
  if (staged.empty()) return;
  staged += ".new";
  std::error_code ec;
  fs::remove(staged, ec);
}

bool relaunchApplication() {
  const std::string path = appImagePath();
  if (path.empty()) return false;
  const pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    setsid();
    execl(path.c_str(), path.c_str(), (char *)nullptr);
    _exit(127);
  }
  return true;
}

#endif
