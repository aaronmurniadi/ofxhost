#include "platform/SpektraCrashWorkaround.h"

#include "platform/Paths.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__APPLE__)

#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <mach-o/dyld.h>

#include <sys/stat.h>

namespace {

constexpr int kMaxFrames = 48;

char gMarkerPath[4096];
char gExePath[4096];
char **gArgv = nullptr;
volatile sig_atomic_t gWorkaroundActive = 0;
bool gJustRecovered = false;

bool containsCi(const char *hay, const char *needle) {
  if (!hay || !needle || !needle[0]) return false;
  for (const char *h = hay; *h; ++h) {
    const char *a = h;
    const char *b = needle;
    while (*a && *b) {
      char ca = *a;
      char cb = *b;
      if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
      if (ca != cb) break;
      ++a;
      ++b;
    }
    if (!*b) return true;
  }
  return false;
}

// The faulting instruction is inside Apple's compiler. The plugin is further
// up the same stack, so both images have to be present: a Spektrafilm frame,
// and a frame in the AGX/Metal compile it asked for.
bool stackIsSpektrafilmPipelineCompile() {
  void *frames[kMaxFrames];
  const int n = backtrace(frames, kMaxFrames);
  bool spektra = false;
  bool metalCompile = false;
  for (int i = 0; i < n; ++i) {
    Dl_info info;
    std::memset(&info, 0, sizeof(info));
    if (!dladdr(frames[i], &info)) continue;
    if (containsCi(info.dli_fname, "spektrafilm")) spektra = true;
    if (containsCi(info.dli_fname, "AGXMetal") || containsCi(info.dli_fname, "Metal.framework"))
      metalCompile = true;
    if (containsCi(info.dli_sname, "createMetalPipelines") ||
        containsCi(info.dli_sname, "acquireMetalSharedBackend") ||
        containsCi(info.dli_sname, "loadMetalPipeline") ||
        containsCi(info.dli_sname, "prewarmNativeRenderer"))
      metalCompile = true;
  }
  return spektra && metalCompile;
}

bool noteCaughtCrash() {
  const char text[] = "caught\n";
  const int fd = open(gMarkerPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  const ssize_t n = write(fd, text, sizeof(text) - 1);
  close(fd);
  return n == (ssize_t)(sizeof(text) - 1);
}

[[noreturn]] void reraise(int sig) {
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_handler = SIG_DFL;
  sigaction(sig, &sa, nullptr);
  raise(sig);
  _exit(128 + sig);
}

void onFatalSignal(int sig, siginfo_t *, void *) {
  // Already running with the cache forced off, or a second thread faulted while
  // the first was restarting. Continuing would loop. Let the system report it.
  if (gWorkaroundActive) reraise(sig);
  static volatile sig_atomic_t busy = 0;
  if (busy) reraise(sig);
  busy = 1;
  if (!stackIsSpektrafilmPipelineCompile() || !gMarkerPath[0] || !gExePath[0] || !gArgv) reraise(sig);
  // Without the marker the restarted process would compile the same way and
  // fault again. Report the original crash instead of looping.
  if (!noteCaughtCrash()) reraise(sig);
  const char msg[] =
      "OfxHost caught a Spektrafilm Metal pipeline-cache crash and is restarting "
      "with SPEKTRAFILM_PIPELINE_CACHE=0.\n";
  const ssize_t wrote = write(STDERR_FILENO, msg, sizeof(msg) - 1);
  (void)wrote;
  execv(gExePath, gArgv);
  reraise(sig);
}

void armHandler() {
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_sigaction = onFatalSignal;
  sa.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &sa, nullptr);
  sigaction(SIGBUS, &sa, nullptr);
}

bool readMarker(char *buf, size_t cap) {
  if (!gMarkerPath[0] || cap == 0) return false;
  const int fd = open(gMarkerPath, O_RDONLY);
  if (fd < 0) return false;
  const ssize_t n = read(fd, buf, cap - 1);
  close(fd);
  if (n < 0) return false;
  buf[n] = '\0';
  return true;
}

void rememberMarkerPath() {
  gMarkerPath[0] = '\0';
  const std::filesystem::path dir = userConfigDir();
  if (dir.empty()) return;
  const std::filesystem::path marker = dir / "spektrafilm-pipeline-cache";
  const std::string text = marker.string();
  if (text.size() >= sizeof(gMarkerPath)) return;
  std::memcpy(gMarkerPath, text.c_str(), text.size() + 1);
}

void rememberExePath() {
  gExePath[0] = '\0';
  char raw[sizeof(gExePath)];
  uint32_t sz = sizeof(raw);
  if (_NSGetExecutablePath(raw, &sz) != 0) return;
  if (!realpath(raw, gExePath)) std::memcpy(gExePath, raw, std::strlen(raw) + 1);
}

}  // namespace

void installSpektrafilmCrashWorkaround(int, char **argv) {
  gArgv = argv;
  rememberExePath();
  rememberMarkerPath();
  char state[32];
  if (readMarker(state, sizeof(state))) {
    // The plugin reads this with getenv while it builds pipelines. Forcing it
    // here, before any plugin is loaded, is what skips the archive compile.
    setenv("SPEKTRAFILM_PIPELINE_CACHE", "0", 1);
    gWorkaroundActive = 1;
    gJustRecovered = std::strncmp(state, "caught", 6) == 0;
    std::fprintf(stderr,
                 "[metal] SPEKTRAFILM_PIPELINE_CACHE=0 after a Spektrafilm pipeline compile crash. "
                 "Delete %s to try the cache again.\n",
                 gMarkerPath);
    if (gJustRecovered) {
      const int fd = open(gMarkerPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (fd >= 0) {
        const char applied[] = "applied\n";
        const ssize_t n = write(fd, applied, sizeof(applied) - 1);
        close(fd);
        (void)n;
      }
    }
  }
  if (gExePath[0] && gMarkerPath[0]) armHandler();
}

bool spektrafilmPipelineCacheJustRecovered() { return gJustRecovered; }

#else

void installSpektrafilmCrashWorkaround(int, char **) {}

bool spektrafilmPipelineCacheJustRecovered() { return false; }

#endif
