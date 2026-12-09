// SPDX-License-Identifier: GPL-3.0-or-later
#include "system.h"

#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#if defined(__PROSPERO__)
#include <sys/sysctl.h>
#include <ucontext.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

static const char kLogDir[] = "/data/disk-space-analyzer/log";
static const int kKeepDays = 10;
// Holds "<pid> <start time>" while the app runs; LogClose removes it. One
// left behind at start means the last run did not stop on its own.
[[maybe_unused]] static const char kRunMark[] = "/data/disk-space-analyzer/running";

static std::mutex g_log_mu;
static bool g_log_on = false;  // file logging (PS5 only)
static FILE* g_log = nullptr;
static char g_log_day[16];     // date of the open file, YYYY-MM-DD
static std::atomic<int> g_log_fd{-1};  // g_log's descriptor, for the crash handler
// A day's file stops growing here: a line logged in a loop by mistake must not
// fill the console's storage. A normal day is well under 1 MiB.
static const long kMaxDayBytes = 16l * 1024 * 1024;
static long g_log_bytes = 0;  // size of the open file

// Which thread wrote a line: a name from LogThread, or "t<n>" in start order.
static thread_local const char* t_tag = nullptr;
static thread_local int t_num = 0;
static std::atomic<int> g_threads{0};

void LogThread(const char* tag) { t_tag = tag; }

static const char* ThreadTag(char buf[16]) {
  if (t_tag) return t_tag;
  if (!t_num) t_num = ++g_threads;
  std::snprintf(buf, 16, "t%d", t_num);
  return buf;
}

static void DayOf(time_t t, char out[16]) {
  struct tm tm;
  localtime_r(&t, &tm);
  std::strftime(out, 16, "%Y-%m-%d", &tm);
}

// Opens the file for `day` (YYYY-MM-DD.log), closing the previous one. Caller holds g_log_mu.
static void OpenDay(const char* day) {
  if (g_log) std::fclose(g_log);
  std::snprintf(g_log_day, sizeof g_log_day, "%s", day);
  std::string path = std::string(kLogDir) + "/" + day + ".log";
  g_log = std::fopen(path.c_str(), "a");
  g_log_fd = g_log ? fileno(g_log) : -1;
  struct stat st;
  g_log_bytes = g_log && fstat(fileno(g_log), &st) == 0 ? (long)st.st_size : 0;
}

// YYYY-MM-DD.log files in kLogDir, oldest first.
[[maybe_unused]] static std::vector<std::string> LogFiles() {
  std::vector<std::string> out;
  if (DIR* d = opendir(kLogDir)) {
    while (struct dirent* e = readdir(d))
      if (std::strlen(e->d_name) == 14 && std::strcmp(e->d_name + 10, ".log") == 0) out.push_back(e->d_name);
    closedir(d);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// The last `max` bytes of a file, or "" when it cannot be read.
[[maybe_unused]] static std::string Tail(const std::string& path, size_t max) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return "";
  std::fseek(f, 0, SEEK_END);
  long size = std::ftell(f);
  long from = size > (long)max ? size - (long)max : 0;
  std::fseek(f, from, SEEK_SET);
  std::string s((size_t)(size - from), '\0');
  s.resize(std::fread(&s[0], 1, s.size(), f));
  std::fclose(f);
  return s;
}

std::string LogText(size_t max) {
  std::string out;
#if defined(__PROSPERO__)
  std::lock_guard<std::mutex> lock(g_log_mu);
  auto files = LogFiles();
  // Newest first, until `max` bytes: today's file, then the days before.
  for (auto it = files.rbegin(); it != files.rend() && out.size() < max; ++it)
    out = "==> " + *it + " <==\n" + Tail(std::string(kLogDir) + "/" + *it, max - out.size()) + "\n" + out;
#else
  (void)max;
#endif
  return out;
}

// ---------------------------------------------------------------- crash handler
// Only async-signal-safe calls in here: write, fsync, _exit.

static char* PutStr(char* p, const char* s) {
  while (*s) *p++ = *s++;
  return p;
}

static char* PutHex(char* p, uint64_t v) {
  char tmp[16];
  int n = 0;
  do tmp[n++] = "0123456789abcdef"[v & 15]; while (v >>= 4);
  p = PutStr(p, "0x");
  while (n) *p++ = tmp[--n];
  return p;
}

static char* PutDec(char* p, int64_t v) {
  if (v < 0) *p++ = '-', v = -v;
  char tmp[20];
  int n = 0;
  do tmp[n++] = (char)('0' + v % 10); while (v /= 10);
  while (n) *p++ = tmp[--n];
  return p;
}

// Writes to stderr and to the day's file, synced.
static void CrashWrite(const char* line, size_t len) {
  (void)!write(2, line, len);
  int fd = g_log_fd.load();
  if (fd >= 0) {
    (void)!write(fd, line, len);
    fsync(fd);
  }
}

#if defined(__PROSPERO__)
// A code address the way the README's lookup wants it: an offset from LogOpen
// when it is in this ELF, the plain address (a system library) otherwise.
static char* PutCode(char* p, uint64_t addr) {
  int64_t off = (int64_t)(addr - (uint64_t)(uintptr_t)&LogOpen);
  if (off > -(64ll << 20) && off < (64ll << 20)) {
    p = PutStr(p, "LogOpen");
    if (off >= 0) *p++ = '+';
    return PutDec(p, off);
  }
  return PutHex(p, addr);
}
#endif

#if defined(__PROSPERO__)
// The registers at the fault. The PS5 keeps them 48 bytes further into the
// context than the SDK's ucontext_t says (as the PS4 does; measured on 13.60:
// rip at +224, not +176). Null when they do not look right: the handler runs
// on the faulting thread's stack, so its rsp must sit just above `here`.
static const mcontext_t* FaultRegisters(void* ctx, const void* here) {
  if (!ctx) return nullptr;
  auto* mc = (const mcontext_t*)((const char*)ctx + offsetof(ucontext_t, uc_mcontext) + 48);
  uint64_t sp = (uint64_t)mc->mc_rsp, h = (uint64_t)(uintptr_t)here;
  return sp > h && sp - h < (1u << 20) ? mc : nullptr;
}
#endif

static void OnFatalSignal(int sig, siginfo_t* info, void* ctx) {
  char line[512];
  char* p = PutStr(line, "CRASH signal ");
  p = PutDec(p, sig);
  p = PutStr(p, " code ");
  p = PutDec(p, info ? info->si_code : 0);
  p = PutStr(p, " addr ");
  p = PutHex(p, info ? (uint64_t)(uintptr_t)info->si_addr : 0);
#if defined(__PROSPERO__)
  // pc minus LogOpen's address is the same offset in the unstripped ELF,
  // so llvm-addr2line names the function (see README, Reporting a crash).
  const mcontext_t* mc = FaultRegisters(ctx, line);
  p = PutStr(p, " pc ");
  p = mc ? PutCode(p, (uint64_t)mc->mc_rip) : PutStr(p, "?");
#else
  (void)ctx;
#endif
  p = PutStr(p, " thread ");
  p = PutStr(p, t_tag ? t_tag : "?");
  p = PutStr(p, " time ");  // seconds since 1970: how long after the last line
  p = PutDec(p, (int64_t)time(nullptr));
  *p++ = '\n';
  CrashWrite(line, (size_t)(p - line));
#if defined(__PROSPERO__)
  // The callers, after the line above is safe on disk: a crash inside a system
  // library (memcpy) has a pc that names nothing, its callers do. Follows the
  // frame pointers (-fno-omit-frame-pointer) while they stay on this stack; a
  // bad one faults here and ends the process, with the first line kept.
  if (mc) {
    uint64_t sp = (uint64_t)mc->mc_rsp, fp = (uint64_t)mc->mc_rbp;
    p = PutStr(line, "CRASH callers");
    for (int i = 0; i < 12 && fp >= sp && fp - sp < (1u << 20) && (fp & 7) == 0; i++) {
      uint64_t next = ((const uint64_t*)fp)[0], ret = ((const uint64_t*)fp)[1];
      if (!ret) break;
      *p++ = ' ';
      p = PutCode(p, ret);
      if (next <= fp) break;
      fp = next;
    }
    *p++ = '\n';
    CrashWrite(line, (size_t)(p - line));
  }
#endif
  // End now. Raising the signal again with the default action leaves the
  // process stopped for the PS5's crash reporter (measured on 13.60): nothing
  // can kill it, and it keeps the port until the console restarts.
  _exit(128 + sig);
}

static void InstallCrashHandler() {
  struct sigaction sa;
  std::memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = OnFatalSignal;
  sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
  sigemptyset(&sa.sa_mask);
  for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS}) sigaction(sig, &sa, nullptr);
}

// Removes YYYY-MM-DD.log files from more than kKeepDays days ago.
[[maybe_unused]] static void RemoveOldLogs() {
  char cutoff[16];
  DayOf(std::time(nullptr) - (time_t)kKeepDays * 24 * 60 * 60, cutoff);
  DIR* d = opendir(kLogDir);
  if (!d) return;
  while (struct dirent* e = readdir(d)) {
    const char* n = e->d_name;
    // Names sort by date, so a plain string compare finds the old ones.
    if (std::strlen(n) == 14 && std::strcmp(n + 10, ".log") == 0 && std::strncmp(n, cutoff, 10) < 0)
      unlink((std::string(kLogDir) + "/" + n).c_str());
  }
  closedir(d);
}

void LogOpen(const std::string& about) {
  LogThread("main");
#if defined(__PROSPERO__)
  // Logs of older builds: disk-analyzer, then a single disk-space-analyzer.log.
  unlink("/data/disk-analyzer/disk-analyzer.log");
  rmdir("/data/disk-analyzer");
  unlink("/data/disk-space-analyzer/disk-space-analyzer.log");
  mkdir("/data/disk-space-analyzer", 0755);
  mkdir(kLogDir, 0755);
  RemoveOldLogs();
  // The previous run's last line, read before this run writes any: after a
  // kernel panic it is what the app was doing, even on another day's file.
  std::string last;
  auto files = LogFiles();
  if (!files.empty()) {
    last = Tail(std::string(kLogDir) + "/" + files.back(), 1024);
    while (!last.empty() && last.back() == '\n') last.pop_back();
    size_t nl = last.rfind('\n');
    if (nl != std::string::npos) last = last.substr(nl + 1);
  }
  char day[16];
  DayOf(std::time(nullptr), day);
  {
    std::lock_guard<std::mutex> lock(g_log_mu);
    g_log_on = true;
    OpenDay(day);
  }
  InstallCrashHandler();
  Log("---------------------------------------- start, pid %ld, %s", (long)getpid(), about.c_str());
  long pid = 0, started = 0;
  if (FILE* f = std::fopen(kRunMark, "r")) {
    if (std::fscanf(f, "%ld %ld", &pid, &started) != 2) pid = 0;
    std::fclose(f);
    struct timeval boot{};
    size_t len = sizeof boot;
    int mib[2] = {CTL_KERN, KERN_BOOTTIME};
    bool rebooted = sysctl(mib, 2, &boot, &len, nullptr, 0) == 0 && started < (long)boot.tv_sec;
    if (rebooted)
      Log("previous run (pid %ld) did not stop before the console restarted: a kernel panic, a "
          "freeze, power loss or a shutdown while it ran", pid);
    else if (pid > 0 && kill((pid_t)pid, 0) == 0)
      Log("previous run (pid %ld) is still running; it will be replaced", pid);
    else
      Log("previous run (pid %ld) ended without stopping: killed or crashed", pid);
    Log("previous run's last line: %s", last.c_str());
  }
  if (FILE* f = std::fopen(kRunMark, "w")) {
    std::fprintf(f, "%ld %ld\n", (long)getpid(), (long)std::time(nullptr));
    std::fclose(f);
  }
  Log("code anchor: LogOpen at %p (for crash pc offsets)", (void*)&LogOpen);
#else
  InstallCrashHandler();
  Log("start, pid %ld, %s", (long)getpid(), about.c_str());
#endif
}

void LogClose() {
#if defined(__PROSPERO__)
  unlink(kRunMark);
#endif
}

void Log(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  std::fprintf(stderr, "[disk-space-analyzer] %s\n", buf);
  std::lock_guard<std::mutex> lock(g_log_mu);
  if (!g_log_on) return;
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  time_t now = tv.tv_sec;
  char day[16];
  DayOf(now, day);
  if (std::strcmp(day, g_log_day) != 0) OpenDay(day);  // past midnight: start the new day's file
  if (g_log && g_log_bytes < kMaxDayBytes) {
    struct tm tm;
    localtime_r(&now, &tm);
    char when[32], tag[16];
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
    // 2026-12-03 18:49:01.123 [scan] walk /mnt/usb0: 1200 items, at ...
    int n = std::fprintf(g_log, "%s.%03d [%s] %s\n", when, (int)(tv.tv_usec / 1000), ThreadTag(tag), buf);
    if (n > 0) g_log_bytes += n;
    if (g_log_bytes >= kMaxDayBytes)
      std::fprintf(g_log, "%s.%03d [%s] log full for today (%ld MiB): no more lines until midnight\n", when,
                   (int)(tv.tv_usec / 1000), ThreadTag(tag), kMaxDayBytes >> 20);
    // Onto the disk, not just the kernel's cache: a kernel panic loses what
    // is only cached, and the last lines are the ones that show the cause.
    std::fflush(g_log);
    fsync(fileno(g_log));
  }
}

std::string LogSafe(const std::string& s, size_t max) {
  std::string out = s.size() > max ? s.substr(0, max) + "..." : s;
  for (char& c : out)
    if ((unsigned char)c < 0x20 || c == 0x7f) c = '?';
  return out;
}

bool LogDue(long long* last, int ms) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
  if (*last && now - *last < ms) return false;
  *last = now;
  return true;
}

#if defined(__PROSPERO__)
extern "C" int sceKernelGetCpuTemperature(uint32_t* celsius);
#endif

std::string Health() {
  char b[96];
  struct rusage ru;
  getrusage(RUSAGE_SELF, &ru);
#if defined(__PROSPERO__)
  uint32_t c = 0;
  if (sceKernelGetCpuTemperature(&c) == 0)
    std::snprintf(b, sizeof b, "cpu %u C, peak memory %ld KiB", c, (long)ru.ru_maxrss);
  else
#endif
    std::snprintf(b, sizeof b, "peak memory %ld KiB", (long)ru.ru_maxrss);
  return b;
}

#if defined(__PROSPERO__)
extern "C" {
typedef struct notify_request {
  char useless1[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);
}
#endif

void Notify(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  Log("notify: %s", buf);
#if defined(__PROSPERO__)
  notify_request_t req;
  std::memset(&req, 0, sizeof req);
  std::snprintf(req.message, sizeof req.message, "%s", buf);
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
#endif
}
