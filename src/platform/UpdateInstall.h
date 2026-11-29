#pragma once

#include <string>

// Replacing the running installation with a downloaded release package. The
// platform decides what "installation" means: an app bundle on macOS, the single
// executable on Windows, and the AppImage on Linux. A build that was not started
// from one of those cannot replace itself, and updateInstallBlocker() says so.

struct UpdateInstallResult {
  bool ok = false;
  std::string error;
};

// Why this build cannot replace itself, or an empty string when it can.
std::string updateInstallBlocker();

// Replaces the running installation with the package at packagePath. The file
// may be deleted afterwards. On success the new version is in place and starts
// with relaunchApplication().
UpdateInstallResult installUpdate(const std::string &packagePath);

// Removes anything an earlier update left beside the installation. Called once
// at start-up, before the window opens.
void cleanupPreviousUpdate();

// Starts the installed version. Returns false when it could not be started.
bool relaunchApplication();
