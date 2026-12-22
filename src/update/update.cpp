// SPDX-License-Identifier: GPL-3.0-or-later
#include "update/update.h"

#include <pthread.h>

#include <ctime>
#include <mutex>

#include "build_info.h"
#include "http.h"
#include "system.h"
#include "update/payload_manager.h"
#include "update/release_notes.h"

namespace {

const time_t kRecheckSec = 60 * 60;  // after a check that worked
const time_t kRetrySec = 5 * 60;     // after one that failed
// Asked checks (app opened or brought back) wait this long after the last one.
const time_t kMinGapSec = 60;
// Payload Manager asks not to refresh its catalog on every start: asked
// checks get a fresh one at most this often (it rate-limits to 2 minutes).
// Check for Updates in About always asks for one.
const time_t kRefreshGapSec = 10 * 60;

struct State {
  std::mutex mu;
  // idle (never checked), none, available, error, downloading, installing,
  // restarting, failed. A check runs beside it (`checking`), so a known
  // update stays installable while the next check runs.
  std::string state = "idle";
  bool checking = false;
  bool unmanaged = false;  // see UpdateStatus
  std::string pldmgr;      // see UpdateStatus
  bool refresh = false;  // the running check asks Payload Manager for a fresh catalog
  time_t checked = 0, refreshed = 0;
  std::string slot;  // Payload Manager's copy to update
  std::string latest;
  std::string error;
  std::vector<ReleaseNote> notes;  // versions after this one, up to `notes_for`
  std::string notes_for;           // the latest version the notes were read for
};
State g;

bool Spawn(void* (*fn)(void*)) {
  pthread_t t;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  bool ok = pthread_create(&t, &attr, fn, nullptr) == 0;
  pthread_attr_destroy(&attr);
  return ok;
}

bool Busy() { return g.state == "downloading" || g.state == "installing" || g.state == "restarting"; }

// What changed since this copy: read once for each newer version found.
// Without them the update is still shown, and the next check tries again.
void ReadNotes(const std::string& latest) {
  {
    std::lock_guard<std::mutex> lock(g.mu);
    if (g.notes_for == latest) return;
  }
  std::vector<ReleaseNote> notes;
  std::string err;
  if (!FetchReleaseNotes(latest, &notes, &err)) {
    Log("update notes: %s", err.c_str());
    return;
  }
  std::lock_guard<std::mutex> lock(g.mu);
  g.notes = std::move(notes);
  g.notes_for = latest;
}

void* CheckThread(void*) {
  bool refresh;
  {
    std::lock_guard<std::mutex> lock(g.mu);
    refresh = g.refresh;
  }
  pldmgr::Copy copy;
  pldmgr::Reach reach;
  bool managed = pldmgr::FindCopy(refresh, &copy, &reach);
  bool answered = reach == pldmgr::Reach::kAnswered;
  bool ok = !managed || !copy.latest.empty();
  bool newer = managed && ok && CompareVersions(copy.latest, AppVersion()) > 0;
  if (newer) ReadNotes(copy.latest);

  std::lock_guard<std::mutex> lock(g.mu);
  g.checking = false;
  g.checked = std::time(nullptr);
  g.unmanaged = answered && !managed;
  g.pldmgr = answered                       ? "ok"
             : reach == pldmgr::Reach::kOff   ? "off"
             : reach == pldmgr::Reach::kNoApi ? "no_api"
                                              : "down";
  if (!ok) {
    Log("update check failed: Payload Manager could not read its catalog");
    // A failed check does not hide an update already found, and an install
    // started meanwhile owns the state.
    if (!Busy() && g.state != "available") {
      g.state = "error";
      g.error = "Payload Manager could not check for updates";
    }
    return nullptr;
  }
  if (managed)
    Log("update check: latest %s, running %s%s", copy.latest.c_str(), AppVersion(), newer ? ": update available" : "");
  if (Busy()) return nullptr;
  g.slot = copy.slot;
  g.latest = copy.latest;
  g.error.clear();
  g.state = newer ? "available" : "none";
  return nullptr;
}

// Payload Manager stores the new version and starts it.
bool Install(std::string* err) {
  std::string slot;
  {
    std::lock_guard<std::mutex> lock(g.mu);
    slot = g.slot;
  }
  // The slot key can change while the app runs (reinstalled from elsewhere).
  pldmgr::Copy copy;
  if (pldmgr::FindCopy(false, &copy)) slot = copy.slot;
  std::string version;
  if (!pldmgr::Update(&slot, &version, err)) return false;
  // Starting a copy that is not newer would replace this one with it.
  if (CompareVersions(version, AppVersion()) <= 0) {
    *err = "Payload Manager has v" + version + ", which is not newer than this version";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(g.mu);
    g.latest = version;
    g.state = "installing";
  }
  Log("update: launching v%s from Payload Manager", version.c_str());
  return pldmgr::Launch(slot, err);
}

void* InstallThread(void*) {
  std::string err;
  if (Install(&err)) {
    {
      std::lock_guard<std::mutex> lock(g.mu);
      g.state = "restarting";
    }
    // Step aside at once rather than wait to be stopped: the new copy finds
    // an older one by thread name, which can miss (the kernel may list the
    // process under a worker thread's name), and would then take the next
    // port instead of ours. Stopping only after the new copy was started
    // keeps this one running when that fails.
    Log("update: new version started, stopping this copy");
    Stop();
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(g.mu);
  Log("update failed: %s", err.c_str());
  g.state = "failed";
  g.error = err;
  return nullptr;
}

}  // namespace

UpdateStatus GetUpdateStatus(UpdateCheck check) {
  std::lock_guard<std::mutex> lock(g.mu);
  time_t now = std::time(nullptr);
  time_t age = now - g.checked;
  bool idle = g.state == "idle" || g.state == "none" || g.state == "available" ||
              g.state == "error" || g.state == "failed";
  bool manual = check == UpdateCheck::kManual;
  bool asked = manual || check == UpdateCheck::kAsked;
  bool due = manual || g.state == "idle" || (asked && age >= kMinGapSec) ||
             ((g.state == "none" || g.state == "available") && age >= kRecheckSec) ||
             (g.state == "error" && age >= kRetrySec);
  if (idle && due && !g.checking) {
    g.refresh = manual || (asked && now - g.refreshed >= kRefreshGapSec);
    if (g.refresh) g.refreshed = now;
    g.checking = Spawn(CheckThread);
  }
  UpdateStatus s;
  s.state = g.state == "idle" ? "checking" : g.state;
  s.checking = g.checking;
  s.unmanaged = g.unmanaged;
  s.pldmgr = g.pldmgr;
  s.current = AppVersion();
  s.latest = g.latest;
  s.error = g.error;
  if (g.notes_for == g.latest) s.notes = g.notes;
  return s;
}

bool StartUpdate(std::string* err) {
  std::lock_guard<std::mutex> lock(g.mu);
  if (g.state != "available" && g.state != "failed") {
    *err = Busy() ? "An update is already being installed" : "No update available";
    return false;
  }
  g.state = "downloading";
  g.error.clear();
  if (!Spawn(InstallThread)) {
    g.state = "failed";
    *err = g.error = "Could not start the update";
    return false;
  }
  return true;
}

bool UpdateInstalling() {
  std::lock_guard<std::mutex> lock(g.mu);
  return Busy();
}
