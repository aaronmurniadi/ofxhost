// The release-package download and install, on its own thread. start() returns
// at once; the UI reads progress and the answer with pump(), once per frame.
// A failure never stops the host: the modal names it and the release page stays
// one click away.

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

struct UpdateDownload {
  enum class State { Idle, Downloading, Installing, Ready, Failed };

  State state = State::Idle;
  std::string error;      // why the last attempt failed
  std::string assetName;  // package being installed, for the status line
  long long received = 0;  // bytes written so far
  long long total = 0;     // bytes expected, 0 when unknown

  UpdateDownload() = default;
  UpdateDownload(const UpdateDownload &) = delete;
  UpdateDownload &operator=(const UpdateDownload &) = delete;
  ~UpdateDownload();

  // Downloads the package, then installs it over the running copy. An attempt
  // that is already running is left alone.
  void start(const std::string &tag, const std::string &url, const std::string &name, long long size);

  // Publishes progress and the answer of a finished attempt. Call once per
  // frame on the UI thread.
  void pump();

  // Stops an attempt that is still running; it finishes with State::Failed.
  void cancel();

 private:
  void run(const std::string &tag, const std::string &url, const std::string &name);
  static void progress(void *user, long long received, long long expectedTotal);
  void publish(State state, std::string error, bool finished);

  std::mutex mutex_;
  std::thread worker_;  // touched only by the UI thread
  bool running_ = false;
  bool finished_ = false;  // pending_ holds an answer pump() has not read yet
  State pendingState_ = State::Idle;
  std::string pendingError_;

  std::atomic<bool> cancel_{false};
  std::atomic<long long> received_{0};
  std::atomic<long long> total_{0};
};
