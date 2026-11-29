#pragma once

#include <atomic>
#include <string>

// Streams one HTTPS GET into a file. This is the release-package download, not
// the small JSON read of platform/Http.h: the body is written as it arrives, so
// a large installer never sits in memory.
struct HttpDownloadResult {
  bool ok = false;    // the whole body arrived and was written
  int status = 0;     // HTTP status code, 0 when no response arrived
  std::string error;  // why the transfer failed, for the update modal
};

// Called on the worker thread as the file grows. expectedTotal is the size the
// release listed, or 0 when it did not name one.
using HttpDownloadProgress = void (*)(void *user, long long received, long long expectedTotal);

// Downloads url to destPath, creating or truncating it. expectedTotal feeds the
// progress callback; the server's own length wins when it sends one. cancel is
// polled between chunks: a set flag aborts the transfer and removes the partial
// file. timeoutSeconds bounds a stall, not the whole transfer.
HttpDownloadResult httpDownload(const std::string &url, const std::string &userAgent,
                                const std::string &destPath, long long expectedTotal, int timeoutSeconds,
                                const std::atomic<bool> &cancel, HttpDownloadProgress progress, void *user);
