// Apple body of platform/UpdateInstall.h: the release package is a .dmg that
// holds OfxHost.app. The running bundle is renamed aside, the new one is moved
// into its place, and the old one is removed. None of this needs a privileged
// helper when the app sits in a writable folder.

#include "platform/UpdateInstall.h"

#include "platform/Paths.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Runs a tool and waits for it. Returns its exit status, or -1 when it could not
// be started or was killed.
int runTool(const char *tool, const std::vector<std::string> &arguments) {
  const pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>(tool));
    for (const std::string &argument : arguments) argv.push_back(const_cast<char *>(argument.c_str()));
    argv.push_back(nullptr);
    execv(tool, argv.data());
    _exit(127);
  }
  int status = 0;
  for (;;) {
    const pid_t waited = waitpid(pid, &status, 0);
    if (waited == pid) break;
    if (waited < 0 && errno == EINTR) continue;
    return -1;
  }
  if (!WIFEXITED(status)) return -1;
  return WEXITSTATUS(status);
}

// The bundle that holds the running executable, or an empty path when the
// executable does not sit inside one.
fs::path appBundle() {
  const fs::path binary = exeDir();
  if (binary.empty()) return {};
  const fs::path contents = binary.parent_path();
  const fs::path bundle = contents.parent_path();
  if (contents.filename() != "Contents" || bundle.extension() != ".app") return {};
  return bundle;
}

}  // namespace

std::string updateInstallBlocker() {
  const fs::path bundle = appBundle();
  if (bundle.empty()) return "Only OfxHost.app can update itself. Download the release from the release page instead.";
  if (access(bundle.parent_path().c_str(), W_OK) != 0)
    return "The folder that holds OfxHost.app is not writable. Move the app to a writable folder, or install the release from the release page.";
  return {};
}

UpdateInstallResult installUpdate(const std::string &packagePath) {
  const fs::path bundle = appBundle();
  if (bundle.empty()) return {false, "Only OfxHost.app can update itself."};

  const std::string pid = std::to_string(getpid());
  const fs::path mount = fs::temp_directory_path() / ("ofxhost-update-" + pid);
  std::error_code ec;
  fs::remove_all(mount, ec);
  fs::create_directories(mount, ec);
  if (ec) return {false, "A temporary folder for the update could not be created."};

  const int attached = runTool("/usr/bin/hdiutil",
                               {"attach", packagePath, "-nobrowse", "-readonly", "-noautoopen", "-mountpoint",
                                mount.string()});
  if (attached != 0) {
    fs::remove_all(mount, ec);
    return {false, "The update image could not be opened."};
  }

  fs::path packaged;
  for (const fs::directory_entry &entry : fs::directory_iterator(mount, ec)) {
    if (entry.path().extension() != ".app") continue;
    if (!fs::exists(entry.path() / "Contents" / "MacOS", ec)) continue;
    packaged = entry.path();
    break;
  }

  fs::path staged = bundle;
  staged += ".new-" + pid;
  int copied = -1;
  if (!packaged.empty()) copied = runTool("/usr/bin/ditto", {packaged.string(), staged.string()});

  runTool("/usr/bin/hdiutil", {"detach", mount.string(), "-force"});
  fs::remove_all(mount, ec);

  if (packaged.empty()) return {false, "The update image holds no app."};
  if (copied != 0) {
    fs::remove_all(staged, ec);
    return {false, "The new app could not be copied out of the image."};
  }

  fs::path previous = bundle;
  previous += ".old-" + pid;
  fs::remove_all(previous, ec);
  fs::rename(bundle, previous, ec);
  if (ec) {
    fs::remove_all(staged, ec);
    return {false, "The old app could not be moved aside."};
  }
  fs::rename(staged, bundle, ec);
  if (ec) {
    fs::rename(previous, bundle, ec);
    fs::remove_all(staged, ec);
    return {false, "The new app could not be moved into place."};
  }

  // The running image stays mapped after its file is gone, so the old bundle is
  // safe to delete now.
  fs::remove_all(previous, ec);
  return {true, {}};
}

void cleanupPreviousUpdate() {
  const fs::path bundle = appBundle();
  if (bundle.empty()) return;
  std::error_code ec;
  const fs::path parent = bundle.parent_path();
  const std::string prefix = bundle.filename().string() + ".";
  for (const fs::directory_entry &entry : fs::directory_iterator(parent, ec)) {
    const std::string name = entry.path().filename().string();
    if (name.compare(0, prefix.size(), prefix) != 0) continue;
    if (name.find(".old-") == std::string::npos && name.find(".new-") == std::string::npos) continue;
    fs::remove_all(entry.path(), ec);
  }
}

bool relaunchApplication() {
  const fs::path bundle = appBundle();
  if (bundle.empty()) return false;
  // -n starts a second instance even while this one is still alive.
  return runTool("/usr/bin/open", {"-n", bundle.string()}) == 0;
}
