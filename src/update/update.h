// SPDX-License-Identifier: GPL-3.0-or-later
// Self update through Payload Manager (payload_manager.h).
//
// Only a copy Payload Manager installed from a catalog can be updated: it
// downloads the new version into its own storage (so autoload starts it too)
// and launches it, and this copy stops so the new one gets the port. Without
// Payload Manager, or with a copy sent to the ELF loader by hand, no update
// is offered.
#pragma once

#include <string>
#include <vector>

#include "update/version.h"

// One release's notes (Markdown, as written on GitHub).
struct ReleaseNote {
  std::string version;  // without the leading "v"
  std::string body;
};

struct UpdateStatus {
  // "checking", "none" (up to date, or not installed by Payload Manager),
  // "available", "error" (check failed), "downloading" (Payload Manager
  // updates its copy), "installing" (starting the new copy), "restarting",
  // "failed" (install failed; can be tried again)
  std::string state;
  bool checking = false;  // a check is running (a found update stays installable)
  // Payload Manager answered, but did not install this copy from a catalog
  // (sent to the ELF loader, uploaded, or from a removed source): no updates
  // until it is installed from the catalog. False when it could not be asked.
  bool unmanaged = false;
  // What the last check got from Payload Manager: "ok" (it answered),
  // "down" (no answer), "no_api" (too old for updates), "off" (its API is
  // turned off). Empty before the first check ends.
  std::string pldmgr;
  std::string current;    // AppVersion()
  std::string latest;     // newest version, without the leading "v"
  std::string error;
  // What changed in each version after this one up to `latest`, newest first.
  // Empty until they are read, or when GitHub could not be asked.
  std::vector<ReleaseNote> notes;
};

// When a status request starts a new check.
enum class UpdateCheck {
  kAuto,    // only when none ran recently
  kAsked,   // also when the last one is over a minute old (the app was opened or brought back)
  kManual,  // always, with a fresh catalog (Check for Updates in About)
};

// Starts a check as `check` says. Never blocks on the network.
UpdateStatus GetUpdateStatus(UpdateCheck check = UpdateCheck::kAuto);

// Starts installing the newer version. False (with `err`) when there is none
// or an install is already running.
bool StartUpdate(std::string* err);

// True from StartUpdate until the install fails; stays true once the new copy
// was started, as it stops this one. Nothing that must not be interrupted may
// start meanwhile.
bool UpdateInstalling();
