// SPDX-License-Identifier: GPL-3.0-or-later
//
// Same steps as ps5-web-file-manager's /api/browser/layout: the patch only
// changes how the browser opens next time, so go home, patch, and reopen.
#include "browser_layout.h"

#include "system.h"

#if defined(__PROSPERO__)

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

#include <ps5/kernel.h>

#include "browser_patch.h"

extern "C" {
int sceKernelLoadStartModule(const char*, size_t, const void*, uint32_t, void*, int*);
int sceUserServiceInitialize(const int*);
int sceUserServiceGetForegroundUser(int*);
int sceSystemServiceLaunchWebBrowser(const char*, void*);
}

// "13.60" from 0x13600007.
static std::string FirmwareText(uint32_t fw) {
  char b[16];
  std::snprintf(b, sizeof b, "%x.%02x", fw >> 24, (fw >> 16) & 0xff);
  return b;
}

static bool Supported() { return BrowserPatchSupports(kernel_get_fw_version()); }

std::string BrowserFullscreenJson() {
  return std::string("{\"supported\":") + (Supported() ? "true" : "false") + ",\"firmware\":\"" +
         FirmwareText(kernel_get_fw_version()) + "\",\"newest\":\"" +
         FirmwareText(BrowserPatchNewestFirmware()) + "\"}";
}

// An automatic request this soon after a switch ended means the browser opened
// in a window again right after it: that switch did not take.
static constexpr int64_t kAutoRetakeMs = 60000;

static std::atomic<bool> g_busy{false};
// Automatic switches stopped until a wake or a restart (browser_layout.h).
static std::atomic<bool> g_auto_off{false};
// NowMs() when the last switch ended, 0 for none. Written before g_busy clears.
static std::atomic<int64_t> g_last_end_ms{0};

static int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

static int GoHome() {
  struct {
    uint32_t size;
    int32_t user_id;
  } param = {sizeof(param), -1};
  const int priority = 256;
  sceUserServiceInitialize(&priority);
  int module = sceKernelLoadStartModule("/system_ex/common_ex/lib/libSceShellUIUtil.sprx", 0,
                                        nullptr, 0, nullptr, nullptr);
  if (module < 0) return module;
  auto init = (int (*)())kernel_dynlib_dlsym(-1, (uint32_t)module, "sceShellUIUtilInitialize");
  auto launch = (int (*)(const char*, void*))kernel_dynlib_dlsym(-1, (uint32_t)module,
                                                                  "sceShellUIUtilLaunchByUri");
  if (!init || !launch) return -1;
  init();
  sceUserServiceGetForegroundUser(&param.user_id);
  return launch("pshomeui:navigateToHome?bootCondition=psButton", &param);
}

// Returns false when going home or the patch failed.
static bool Run(bool fullscreen, std::string url) {
  bool ok = false;
  usleep(250 * 1000);  // let the HTTP response reach the page first
  int err = GoHome();
  if (err) {
    Log("browser layout: going home failed: 0x%08X", err);
    Notify("Disk Space Analyzer: could not switch the browser to %s",
           fullscreen ? "full screen" : "a window");
  } else {
    usleep(1000 * 1000);
    // The patch waits on ShellUI with ptrace and waitpid, which an ignored
    // SIGCHLD would break.
    struct sigaction saved, dfl = {};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    if (sigaction(SIGCHLD, &dfl, &saved) == 0) {
      // Before: the patch writes into the browser's process memory.
      Log("browser layout: patching the browser (%s)", fullscreen ? "fullscreen" : "restore");
      int rc = BrowserPatch(fullscreen ? 0 : 1, url.c_str());
      sigaction(SIGCHLD, &saved, nullptr);
      ok = rc != 1;  // 2: it worked, only its cache was not saved
      Log("browser layout: %s patch result %d", fullscreen ? "fullscreen" : "restore", rc);
    }
  }
  // Reopen even when something failed, so the user is not left on home.
  err = sceSystemServiceLaunchWebBrowser(url.c_str(), nullptr);
  if (err) {
    Log("browser layout: reopening the browser failed: 0x%08X", err);
    Notify("Disk Space Analyzer: open it again from Media");
  }
  return ok;
}

struct Job {
  bool fullscreen;
  bool automatic;
  std::string url;
};

static void* RunThread(void* arg) {
  auto* job = (Job*)arg;
  if (!Run(job->fullscreen, job->url) && job->automatic && !g_auto_off.exchange(true))
    Log("browser layout: automatic switches stopped: this one failed");
  delete job;
  g_last_end_ms = NowMs();
  g_busy = false;
  return nullptr;
}

// Whether an automatic switch may run; called holding g_busy.
static bool AutoAllowed() {
  if (g_auto_off) {
    Log("browser layout: no automatic switch: stopped until the console wakes or the payload restarts");
    return false;
  }
  const int64_t end = g_last_end_ms, now = NowMs();
  if (end != 0 && now - end < kAutoRetakeMs) {
    g_auto_off = true;
    Log("browser layout: automatic switches stopped: the browser opened in a window again %lld ms "
        "after the last switch, so it did not take",
        (long long)(now - end));
    return false;
  }
  return true;
}

bool StartBrowserLayout(bool fullscreen, bool automatic, unsigned short port) {
  // The page does not offer it then; this covers an older page.
  if (fullscreen && !Supported()) return false;
  if (g_busy.exchange(true)) return false;
  if (automatic && !AutoAllowed()) {
    g_busy = false;
    return false;
  }
  Log("browser layout: switching to %s%s", fullscreen ? "fullscreen" : "window",
      automatic ? " (automatic)" : "");
  char url[64];
  std::snprintf(url, sizeof url, "http://127.0.0.1:%u/", port);
  auto* job = new Job{fullscreen, automatic, url};
  // The patch keeps large tables on the stack: give it 2 MB, as
  // ps5-web-file-manager does.
  pthread_attr_t attr;
  pthread_t thread;
  int err = pthread_attr_init(&attr);
  if (!err) {
    err = pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
    if (!err) err = pthread_create(&thread, &attr, RunThread, job);
    pthread_attr_destroy(&attr);
  }
  if (err) {
    delete job;
    g_busy = false;
    return false;
  }
  pthread_detach(thread);
  return true;
}

void BrowserLayoutResumed() {
  g_auto_off = false;
  g_last_end_ms = 0;
}

#else

bool StartBrowserLayout(bool, bool, unsigned short) { return false; }
std::string BrowserFullscreenJson() { return ""; }
void BrowserLayoutResumed() {}

#endif
