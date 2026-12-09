// SPDX-License-Identifier: GPL-3.0-or-later
// The install and launch IDs (src/app_identity.cpp): their UUID v8 format, and
// that a saved install ID is kept and a missing or broken one replaced.
//
//   build-desktop/app_identity_test   (make test-identity)
#include <sys/time.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "app_identity.h"
#include "settings.h"

static int failed = 0;

static void Check(const char* name, bool ok, const std::string& detail = "") {
  std::printf("%s%s%s\n", ok ? "ok   " : "FAIL ", name, ok ? "" : (" -- " + detail).c_str());
  failed += !ok;
}

static uint64_t NowMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
}

int main() {
  // 1000 IDs: format, version and variant digits, time prefix, all different.
  std::set<std::string> seen;
  std::string bad;
  for (int i = 0; i < 1000 && bad.empty(); i++) {
    uint64_t before = NowMs();
    std::string id = MakeUuidV8();
    uint64_t ms = std::strtoull(id.substr(0, 8).c_str(), nullptr, 16) << 16 |
                  std::strtoull(id.substr(9, 4).c_str(), nullptr, 16);
    if (id.size() != 36) bad = "length " + std::to_string(id.size()) + ": " + id;
    else if (id[14] != '8') bad = "version digit: " + id;
    else if (std::string("89ab").find(id[19]) == std::string::npos) bad = "variant digit: " + id;
    else if (!IsUuidV8(id)) bad = "IsUuidV8 rejects " + id;
    else if (ms + 1000 < before || ms > NowMs() + 1000) bad = "time prefix not within a second of now: " + id;
    seen.insert(id);
  }
  Check("1000 IDs: 36 characters, version 8, variant 10, time of now", bad.empty(), bad);
  Check("1000 IDs all differ", seen.size() == 1000, std::to_string(seen.size()) + " different");

  // The time prefix is the given time, big-endian.
  std::string at = MakeUuidV8(0x0193a5f27c41ull);
  Check("time prefix big-endian", at.compare(0, 13, "0193a5f2-7c41") == 0, at);

  // IsUuidV8 refuses everything else.
  Check("IsUuidV8 takes a v8", IsUuidV8("0193a5f2-7c41-8d2e-9b4a-3f6e1c2d8a90"));
  for (const char* s : {"", "garbage", "0193a5f2-7c41-7d2e-9b4a-3f6e1c2d8a90",  // version 7
                        "0193a5f2-7c41-8d2e-cb4a-3f6e1c2d8a90",                  // variant 110
                        "0193A5F2-7C41-8D2E-9B4A-3F6E1C2D8A90",                  // upper case
                        "0193a5f2-7c41-8d2e-9b4a-3f6e1c2d8a9",                   // short
                        "0193a5f2-7c41-8d2e-9b4a-3f6e1c2d8a900",                 // long
                        "0193a5f27c41-8d2e-9b4a--3f6e1c2d8a90"})                 // hyphens moved
    Check((std::string("IsUuidV8 refuses \"") + s + "\"").c_str(), !IsUuidV8(s));

  // The install ID: made and saved when there is none, then kept.
  bool made = false;
  std::string first = LoadOrMakeInstallId(&made);
  Check("no saved install ID: a new one", made && IsUuidV8(first), first);
  Check("the new install ID is saved", SettingString("appInstallId") == first, SettingString("appInstallId"));
  std::string again = LoadOrMakeInstallId(&made);
  Check("a saved install ID is kept", !made && again == first, again);

  // A broken saved value: replaced and saved, never kept.
  SetSettingJson("appInstallId", "\"not-an-id\"");
  std::string fixed = LoadOrMakeInstallId(&made);
  Check("a broken install ID: a new one", made && IsUuidV8(fixed) && fixed != first, fixed);
  Check("the replacement is saved", SettingString("appInstallId") == fixed, SettingString("appInstallId"));

  // One per run: the same on every call, and not the install ID.
  std::string launch = AppLaunchId();
  Check("launch ID is a v8 and stays the same", IsUuidV8(launch) && launch == AppLaunchId(), launch);
  Check("launch ID differs from install ID", launch != AppInstallId());
  Check("AppIdentityLine holds both", AppIdentityLine() == std::string("appInstallId ") + AppInstallId() +
                                                              ", appLaunchId " + launch,
        AppIdentityLine());

  std::printf(failed ? "%d failed\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
