// SPDX-License-Identifier: GPL-3.0-or-later
// Disk Space Analyzer: a payload that serves a web UI for finding and
// deleting what takes space. On the PS5 it also adds a tile to the Media tab
// that opens the UI in the console's browser.
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "api.h"
#include "app_identity.h"
#include "browser_layout.h"
#include "build_info.h"
#include "http.h"
#include "launcher.h"
#include "system.h"

#if defined(__PROSPERO__)
#include <sys/sysctl.h>
#include <sys/syscall.h>
#include <sys/types.h>

#include <cstdint>

#include <ps5/kernel.h>

extern "C" int sceKernelGetHwModelName(char* name);

// The kernel keeps 19 characters of a process name. A longer name loses its
// ".elf" ending, and the payload manager then hides the process from its
// Active processes list, which shows only names ending in ".elf".
#define PROCESS_NAME "disk-space-an.elf"
static_assert(sizeof(PROCESS_NAME) - 1 <= 19, "process name must fit in 19 characters");
// Name used by releases up to v1.2.1, stopped as well when this one starts.
static const char* const kOldNames[] = {"disk-space-analyzer.elf"};

// The kernel keeps a short thread name, so a long name comes back cut off.
static bool SameName(const char* name, const char* tdname) {
  size_t n = strnlen(tdname, 32);
  if (n == std::strlen(name)) return std::strncmp(name, tdname, n) == 0;
  return n >= 16 && n < std::strlen(name) && std::strncmp(name, tdname, n) == 0;
}

// pids of the other processes with our name (older copies still running).
static std::vector<pid_t> FindOthers(const char* name) {
  std::vector<pid_t> found;
  int mib[4] = {1, 14, 8, 0};
  size_t size = 0;
  if (sysctl(mib, 4, nullptr, &size, nullptr, 0)) return found;
  std::vector<uint8_t> buf(size);
  pid_t me = getpid();
  if (!sysctl(mib, 4, buf.data(), &size, nullptr, 0)) {
    for (uint8_t* p = buf.data(); p < buf.data() + size;) {
      int structsize = *(int*)p;
      pid_t pid = *(pid_t*)&p[72];
      const char* tdname = (const char*)&p[447];
      if (structsize <= 0) break;
      p += structsize;
      if (SameName(name, tdname) && pid != me && std::find(found.begin(), found.end(), pid) == found.end())
        found.push_back(pid);
    }
  }
  return found;
}

// Other payloads running ("name pid, ..."): a kernel exploit, a patcher or a
// payload touching the same drives is a common cause the user never mentions.
static std::string Payloads() {
  int mib[4] = {1, 14, 8, 0};
  size_t size = 0;
  if (sysctl(mib, 4, nullptr, &size, nullptr, 0)) return "?";
  std::vector<uint8_t> buf(size);
  if (sysctl(mib, 4, buf.data(), &size, nullptr, 0)) return "?";
  std::string out;
  pid_t me = getpid();
  for (uint8_t* p = buf.data(); p < buf.data() + size;) {
    int structsize = *(int*)p;
    if (structsize < 480 || p + structsize > buf.data() + size) break;  // the name ends at 447 + 32
    pid_t pid = *(pid_t*)&p[72];
    std::string name((const char*)&p[447], strnlen((const char*)&p[447], 32));
    p += structsize;
    if (pid != me && name.size() > 4 && name.compare(name.size() - 4, 4, ".elf") == 0)
      out += (out.empty() ? "" : ", ") + name + " " + std::to_string(pid);
  }
  return out.empty() ? "none" : out;
}
#endif

static const unsigned short kDefaultPort = 8833;

int main(int argc, char* argv[]) {
  signal(SIGPIPE, SIG_IGN);
  std::fprintf(stderr, "[disk-space-analyzer] entered main, pid %ld\n", (long)getpid());
  unsigned short port = kDefaultPort;
  std::string web_dir;
  std::vector<std::string> extra;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--port") && i + 1 < argc) port = (unsigned short)std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--web") && i + 1 < argc) web_dir = argv[++i];
    else if (!std::strcmp(argv[i], "-h") || !std::strcmp(argv[i], "--help")) {
      std::printf("Usage: %s [--port N] [--web DIR] [PATH...]\n"
                  "  --port N   first port to try (default %u)\n"
                  "  --web DIR  serve the UI from DIR instead of the built-in copy\n",
                  argv[0], kDefaultPort);
      return 0;
    } else if (argv[i][0] != '-') {
      std::string p = argv[i];
      while (p.size() > 1 && p.back() == '/') p.pop_back();
      extra.push_back(p);
    }
  }

  LogOpen(std::string("version ") + AppVersion() + ", build " + AppBuildId());
  Log("startup: loading settings and IDs");
  const auto identity = AppIdentityLine();
  Log("%s%s", identity.c_str(), AppInstallIdIsNew() ? " (new install)" : "");

#if defined(__PROSPERO__)
  // One instance: replace an older copy so re-sending the ELF updates it.
  Log("startup: checking older instances");
  syscall(SYS_thr_set_name, -1, PROCESS_NAME);
  // Every older copy, not just one: a copy the system holds stopped (after a
  // crash) cannot be killed, and must not keep the others alive.
  std::vector<pid_t> before;
  for (int tries = 0, same = 0; tries < 10; tries++) {
    std::vector<pid_t> old = FindOthers(PROCESS_NAME);
    for (const char* name : kOldNames)
      for (pid_t pid : FindOthers(name)) old.push_back(pid);
    if (old.empty()) break;
    same = old == before ? same + 1 : 0;
    if (same == 3) {  // 3 seconds of SIGKILL changed nothing: go on without waiting more
      for (pid_t pid : old) Log("older instance %d does not stop", (int)pid);
      break;
    }
    for (pid_t pid : old) {
      if (tries == 0) Log("stopping older instance %d", (int)pid);
      kill(pid, SIGKILL);
    }
    before = old;
    sleep(1);
  }
#endif

  Log("startup: finding a free port from %u", port);
  port = FindFreePort(port);
  if (!port) {
    Log("startup failed: no free network port");
    LogClose();
    Notify("Disk Space Analyzer: no free network port");
    return 1;
  }
  Log("startup: initializing API on port %u", port);
  ApiInit(web_dir, extra, port);
  std::string ip = LanAddress();
  std::string url = "http://" + (ip.empty() ? std::string("<PS5 IP>") : ip) + ":" + std::to_string(port);
  Log("version %s, %s", AppVersion(), url.c_str());
#if defined(__PROSPERO__)
  uint32_t fw = kernel_get_fw_version();
  char model[256] = "";
  if (sceKernelGetHwModelName(model) != 0) model[0] = 0;
  model[sizeof model - 1] = 0;
  Log("firmware %x.%02x (0x%08x), console model %s", fw >> 24, (fw >> 16) & 0xff, fw, model[0] ? model : "?");
  Log("other payloads: %s", Payloads().c_str());
  Log("health: %s", Health().c_str());
#endif

  // "Running" is for whoever sends a development or test build: a release
  // starts without a toast, as an app does. A tile that failed is told in every
  // build: without it the user cannot open the app.
  Log("startup: checking launcher");
  const bool tile = InstallLauncher(port) == 0;
  if (!AppIsRelease())
    Notify(tile ? "Disk Space Analyzer %s is running" : "Disk Space Analyzer %s is running\nNo Media tile",
           AppVersion());
  else if (!tile)
    Notify("Disk Space Analyzer: no Media tile");
#if !defined(__PROSPERO__)
  std::printf("Open http://localhost:%u/ (LAN: %s/)\n", port, url.c_str());
  std::fflush(stdout);
#endif

  int rc = Serve(port, ApiHandle, BrowserLayoutResumed);
  usleep(300 * 1000);  // let the last response go out
  Log("stopped");
  LogClose();
  return rc;
}
