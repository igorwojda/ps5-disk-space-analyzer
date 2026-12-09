// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_identity.h"

#include <sys/time.h>
#include <unistd.h>
#if defined(__PROSPERO__)
#include <cstdlib>  // arc4random_buf
#elif defined(__APPLE__)
#include <sys/random.h>  // getentropy
#endif

#include <cstdio>

#include "settings.h"
#include "system.h"

namespace {

const char kInstallIdKey[] = "appInstallId";

// 16 bytes from the system's cryptographic random source, never a seeded or
// time-based generator: two installs started in the same millisecond must
// still differ. The PS5 SDK's libc has no getentropy; its arc4random_buf is
// FreeBSD's, keyed from the kernel's random source (sysctl kern.arandom).
bool RandomBytes(uint8_t* b, size_t n) {
#if defined(__PROSPERO__)
  arc4random_buf(b, n);
  return true;
#else
  return getentropy(b, n) == 0;
#endif
}

uint64_t NowMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
}

bool g_install_new = false;

}  // namespace

std::string MakeUuidV8(uint64_t unix_ms) {
  uint8_t b[16];
  if (!RandomBytes(b, sizeof b)) return "";
  for (int i = 0; i < 6; i++) b[i] = (uint8_t)(unix_ms >> (8 * (5 - i)));
  b[6] = (uint8_t)((b[6] & 0x0F) | 0x80);  // version 8
  b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);  // variant 10
  char out[37];
  std::snprintf(out, sizeof out,
                "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  return out;
}

std::string MakeUuidV8() { return MakeUuidV8(NowMs()); }

bool IsUuidV8(const std::string& s) {
  if (s.size() != 36) return false;
  for (size_t i = 0; i < s.size(); i++) {
    char c = s[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return s[14] == '8' && (s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
}

std::string LoadOrMakeInstallId(bool* made) {
  std::string saved = SettingString(kInstallIdKey);
  if (IsUuidV8(saved)) {
    if (made) *made = false;
    return saved;
  }
  // Missing or not valid: a new one. Never blocks the start: when it cannot be
  // saved, this run still has one, and the next start tries again.
  std::string id = MakeUuidV8();
  if (made) *made = true;
  if (!id.empty()) SetSettingJson(kInstallIdKey, "\"" + id + "\"");
  if (!saved.empty()) Log("appInstallId: the saved one is not valid, made a new one");
  return id;
}

const char* AppInstallId() {
  static const std::string id = LoadOrMakeInstallId(&g_install_new);
  return id.empty() ? "unknown" : id.c_str();
}

bool AppInstallIdIsNew() {
  AppInstallId();
  return g_install_new;
}

const char* AppLaunchId() {
  static const std::string id = MakeUuidV8();
  return id.empty() ? "unknown" : id.c_str();
}

std::string AppIdentityLine() {
  return std::string("appInstallId ") + AppInstallId() + ", appLaunchId " + AppLaunchId();
}
