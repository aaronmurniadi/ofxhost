#include "services/UpdateDownload.h"

#include "core/Version.h"
#include "platform/HttpDownload.h"
#include "platform/UpdateInstall.h"

#include <filesystem>
#include <utility>

namespace fs = std::filesystem;

// Seconds without a byte before the transfer is abandoned. The network of a
// desktop can stall for a while, so this is generous; the check itself is not.
namespace {
constexpr int kDownloadStallSeconds = 600;
}  // namespace

UpdateDownload::~UpdateDownload() {
  cancel();
  if (worker_.joinable()) worker_.join();
}

void UpdateDownload::start(const std::string &tag, const std::string &url, const std::string &name, long long size) {
  if (running_) return;
  if (worker_.joinable()) worker_.join();

  cancel_ = false;
  received_ = 0;
  total_ = size > 0 ? size : 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = true;
    finished_ = false;
    pendingState_ = State::Downloading;
    pendingError_.clear();
  }
  state = State::Downloading;
  error.clear();
  assetName = name;
  worker_ = std::thread(&UpdateDownload::run, this, tag, url, name);
}

void UpdateDownload::run(const std::string &tag, const std::string &url, const std::string &name) {
  (void)tag;
  const fs::path directory = fs::temp_directory_path() / "ofxhost-update";
  std::error_code ec;
  fs::create_directories(directory, ec);
  const fs::path destination = directory / name;

  const std::string agent = std::string("OfxHost/") + hostVersion();
  const HttpDownloadResult downloaded =
      httpDownload(url, agent, destination.string(), total_.load(), kDownloadStallSeconds, cancel_,
                   &UpdateDownload::progress, this);

  if (cancel_.load() || !downloaded.ok || downloaded.status != 200) {
    fs::remove(destination, ec);
    std::string why = "the download did not finish";
    if (!downloaded.error.empty()) why = downloaded.error;
    if (cancel_.load()) why = "the download was cancelled";
    publish(State::Failed, why, true);
    return;
  }

  // The file arrived; replacing the running copy can still fail, and the modal
  // shows why.
  publish(State::Installing, {}, false);
  const UpdateInstallResult installed = installUpdate(destination.string());
  fs::remove(destination, ec);
  if (!installed.ok) {
    publish(State::Failed, installed.error, true);
    return;
  }
  publish(State::Ready, {}, true);
}

void UpdateDownload::progress(void *user, long long received, long long expectedTotal) {
  UpdateDownload *self = static_cast<UpdateDownload *>(user);
  self->received_.store(received);
  self->total_.store(expectedTotal > 0 ? expectedTotal : 0);
}

void UpdateDownload::publish(State next, std::string error, bool finished) {
  std::lock_guard<std::mutex> lock(mutex_);
  pendingState_ = next;
  pendingError_ = std::move(error);
  finished_ = true;
  running_ = !finished;
}

void UpdateDownload::pump() {
  received = received_.load();
  total = total_.load();

  bool hasAnswer = false;
  State next = State::Idle;
  std::string nextError;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_) {
      finished_ = false;
      hasAnswer = true;
      next = pendingState_;
      nextError = pendingError_;
    }
  }
  if (!hasAnswer) return;
  state = next;
  error = std::move(nextError);
}

void UpdateDownload::cancel() {
  cancel_ = true;
  if (worker_.joinable()) worker_.join();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
  }
}
