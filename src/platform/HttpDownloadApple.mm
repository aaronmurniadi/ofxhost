// Apple body of platform/HttpDownload.h: an NSURLSession download task, part of
// the system, writing straight to the destination file. Objective-C++ because
// the header interface is a C++ struct.

#include "platform/HttpDownload.h"

#import <Foundation/Foundation.h>

#include <cstdio>
#include <memory>
#include <mutex>
#include <string>

namespace {

// The completion handler runs on the session's queue and can land after this
// thread stops waiting, so the answer lives on the heap behind a mutex.
struct SharedDownload {
  std::mutex mutex;
  bool done = false;
  bool saved = false;
  int status = 0;
  std::string error;
};

}  // namespace

HttpDownloadResult httpDownload(const std::string &url, const std::string &userAgent,
                                const std::string &destPath, long long expectedTotal, int timeoutSeconds,
                                const std::atomic<bool> &cancel, HttpDownloadProgress progress, void *user) {
  HttpDownloadResult out;

  @autoreleasepool {
    NSURL *requestUrl = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
    if (!requestUrl) {
      out.error = "the download URL could not be parsed";
      return out;
    }
    NSURL *destination = [NSURL fileURLWithPath:[NSString stringWithUTF8String:destPath.c_str()]];

    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:requestUrl];
    request.HTTPMethod = @"GET";
    request.timeoutInterval = (NSTimeInterval)timeoutSeconds;
    [request setValue:[NSString stringWithUTF8String:userAgent.c_str()] forHTTPHeaderField:@"User-Agent"];

    NSURLSessionConfiguration *config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    config.timeoutIntervalForRequest = (NSTimeInterval)timeoutSeconds;
    config.timeoutIntervalForResource = 3600;
    NSURLSession *session = [NSURLSession sessionWithConfiguration:config];

    std::shared_ptr<SharedDownload> shared = std::make_shared<SharedDownload>();
    dispatch_semaphore_t done = dispatch_semaphore_create(0);

    NSURLSessionDownloadTask *task = [session
        downloadTaskWithRequest:request
              completionHandler:^(NSURL *location, NSURLResponse *response, NSError *error) {
                std::lock_guard<std::mutex> lock(shared->mutex);
                if (error) {
                  if (error.code != NSURLErrorCancelled) shared->error = "no answer arrived";
                  else shared->error = "the download was cancelled";
                } else {
                  if ([response isKindOfClass:[NSHTTPURLResponse class]])
                    shared->status = (int)[(NSHTTPURLResponse *)response statusCode];
                  if (shared->status != 200) {
                    shared->error = "the release server answered HTTP " + std::to_string(shared->status);
                  } else {
                    NSFileManager *files = [NSFileManager defaultManager];
                    [files removeItemAtURL:destination error:nil];
                    NSError *saveError = nil;
                    if ([files moveItemAtURL:location toURL:destination error:&saveError]) shared->saved = true;
                    else shared->error = "the update file could not be saved";
                  }
                }
                shared->done = true;
                dispatch_semaphore_signal(done);
              }];
    [task resume];

    // The thread polls instead of waiting on the semaphore alone, so it can
    // report progress, honour a cancel, and give up on a stalled transfer.
    bool timedOut = false;
    long long lastReceived = -1;
    int idleMs = 0;
    for (;;) {
      if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) == 0) break;
      if (cancel.load()) {
        [task cancel];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        break;
      }
      const long long received = (long long)task.countOfBytesReceived;
      long long total = expectedTotal;
      if (total <= 0) total = (long long)task.countOfBytesExpectedToReceive;
      if (progress) progress(user, received, total > 0 ? total : 0);
      if (received != lastReceived) {
        lastReceived = received;
        idleMs = 0;
      } else {
        idleMs += 100;
        if (idleMs >= timeoutSeconds * 1000) {
          timedOut = true;
          [task cancel];
          dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
          break;
        }
      }
    }
    [session finishTasksAndInvalidate];

    {
      std::lock_guard<std::mutex> lock(shared->mutex);
      out.status = shared->status;
      out.error = shared->error;
      out.ok = shared->saved && shared->error.empty();
    }
    if (cancel.load()) {
      out.ok = false;
      out.error = "the download was cancelled";
    } else if (timedOut) {
      out.ok = false;
      out.error = "the download timed out";
    }
    if (!out.ok) {
      NSError *removeError = nil;
      [[NSFileManager defaultManager] removeItemAtURL:destination error:&removeError];
    }
  }

  return out;
}
