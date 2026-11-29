// Windows and Linux body of platform/HttpDownload.h. The Apple implementation
// lives in HttpDownloadApple.mm, because it uses Foundation.

#include "platform/HttpDownload.h"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <winhttp.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

// Closes a WinHTTP handle on every return path.
struct WinHttpHandle {
  HINTERNET handle = nullptr;
  ~WinHttpHandle() {
    if (handle) WinHttpCloseHandle(handle);
  }
};

std::wstring widen(const std::string &text) { return std::wstring(text.begin(), text.end()); }

}  // namespace

HttpDownloadResult httpDownload(const std::string &url, const std::string &userAgent,
                                const std::string &destPath, long long expectedTotal, int timeoutSeconds,
                                const std::atomic<bool> &cancel, HttpDownloadProgress progress, void *user) {
  HttpDownloadResult out;

  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof parts;
  wchar_t host[256] = {};
  wchar_t path[2048] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = (DWORD)(sizeof host / sizeof host[0]);
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = (DWORD)(sizeof path / sizeof path[0]);
  const std::wstring wideUrl = widen(url);
  if (!WinHttpCrackUrl(wideUrl.c_str(), (DWORD)wideUrl.size(), 0, &parts)) {
    out.error = "the download URL could not be parsed";
    return out;
  }

  const std::wstring agent = widen(userAgent);
  WinHttpHandle session{
      WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.handle) {
    out.error = "the network library could not start";
    return out;
  }
  const int timeoutMs = timeoutSeconds * 1000;
  WinHttpSetTimeouts(session.handle, 30000, 30000, timeoutMs, timeoutMs);

  WinHttpHandle connection{WinHttpConnect(session.handle, host, parts.nPort, 0)};
  if (!connection.handle) {
    out.error = "the host could not be reached";
    return out;
  }

  DWORD flags = 0;
  if (parts.nScheme == INTERNET_SCHEME_HTTPS) flags = WINHTTP_FLAG_SECURE;
  WinHttpHandle request{WinHttpOpenRequest(connection.handle, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, flags)};
  if (!request.handle) {
    out.error = "the request could not be created";
    return out;
  }
  DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof redirects);

  if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
    out.error = "the request could not be sent";
    return out;
  }
  if (!WinHttpReceiveResponse(request.handle, nullptr)) {
    out.error = "no answer arrived";
    return out;
  }

  DWORD status = 0;
  DWORD statusSize = sizeof status;
  if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX))
    out.status = (int)status;
  if (out.status != 200) {
    if (out.status == 0) out.error = "no answer arrived";
    else out.error = "the release server answered HTTP " + std::to_string(out.status);
    return out;
  }

  // A server may leave the length out, so the size the release listed stands in.
  long long total = expectedTotal;
  DWORD64 contentLength = 0;
  DWORD contentLengthSize = sizeof contentLength;
  if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
                          WINHTTP_HEADER_NAME_BY_INDEX, &contentLength, &contentLengthSize, WINHTTP_NO_HEADER_INDEX) &&
      contentLength > 0)
    total = (long long)contentLength;

  std::ofstream file(destPath, std::ios::binary | std::ios::trunc);
  if (!file) {
    out.error = "the update file could not be created";
    return out;
  }

  std::vector<char> chunk(64 * 1024);
  long long received = 0;
  for (;;) {
    if (cancel.load()) {
      file.close();
      std::remove(destPath.c_str());
      out.error = "the download was cancelled";
      return out;
    }
    DWORD read = 0;
    if (!WinHttpReadData(request.handle, chunk.data(), (DWORD)chunk.size(), &read)) {
      file.close();
      std::remove(destPath.c_str());
      out.error = "the download was cut short";
      return out;
    }
    if (read == 0) break;
    file.write(chunk.data(), (std::streamsize)read);
    if (!file) {
      file.close();
      std::remove(destPath.c_str());
      out.error = "the update file could not be written";
      return out;
    }
    received += read;
    if (progress) progress(user, received, total);
  }
  file.close();
  if (!file) {
    std::remove(destPath.c_str());
    out.error = "the update file could not be written";
    return out;
  }

  out.ok = true;
  return out;
}

#elif !defined(__APPLE__)

// Linux and the other Unix platforms download with the curl program the desktop
// already ships, the same way platform/Http.cpp reads the release list. The file
// grows while curl runs, so the wait loop reports its size as the progress.

#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

long long fileSize(const std::string &path) {
  struct stat info {};
  if (stat(path.c_str(), &info) != 0) return 0;
  return (long long)info.st_size;
}

}  // namespace

HttpDownloadResult httpDownload(const std::string &url, const std::string &userAgent,
                                const std::string &destPath, long long expectedTotal, int timeoutSeconds,
                                const std::atomic<bool> &cancel, HttpDownloadProgress progress, void *user) {
  HttpDownloadResult out;
  std::remove(destPath.c_str());

  const pid_t pid = fork();
  if (pid < 0) {
    out.error = "curl could not be started";
    return out;
  }
  if (pid == 0) {
    // The progress output is noise here; only curl's exit status matters.
    if (FILE *sink = std::freopen("/dev/null", "w", stderr)) (void)sink;
    const std::string stall = std::to_string(timeoutSeconds);
    execlp("curl", "curl", "--silent", "--show-error", "--location", "--fail", "--connect-timeout", "30",
           "--speed-limit", "1", "--speed-time", stall.c_str(), "--user-agent", userAgent.c_str(), "--output",
           destPath.c_str(), url.c_str(), (char *)nullptr);
    _exit(127);
  }

  int status = 0;
  long long received = 0;
  for (;;) {
    if (cancel.load()) {
      kill(pid, SIGTERM);
      waitpid(pid, &status, 0);
      std::remove(destPath.c_str());
      out.error = "the download was cancelled";
      return out;
    }
    const pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == pid) break;
    if (done < 0) {
      std::remove(destPath.c_str());
      out.error = "the download could not be followed";
      return out;
    }
    received = fileSize(destPath);
    if (progress) progress(user, received, expectedTotal);
    usleep(100 * 1000);
  }

  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    std::remove(destPath.c_str());
    out.error = "the download did not finish";
    return out;
  }

  received = fileSize(destPath);
  if (received <= 0) {
    std::remove(destPath.c_str());
    out.error = "the downloaded file is empty";
    return out;
  }
  if (progress) progress(user, received, expectedTotal);
  out.ok = true;
  out.status = 200;
  return out;
}

#endif
