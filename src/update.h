// SPDX-License-Identifier: GPL-3.0-or-later
// Self update from the project's GitHub releases.
//
// A check reads the latest release and compares its tag with APP_VERSION
// (semver). Installing reads the latest release again, so the newest one is
// installed even if it came out after the check, then downloads its .elf,
// checks it against the SHA-256 GitHub lists for it, and sends it to the ELF
// loader (127.0.0.1:9021, or DSA_LOADER=host:port), then stops this copy so
// the new one gets its port.
//
// Before the hand-over, copies of older releases that start at boot are
// replaced with the new one, so it is also what starts after a restart:
// Payload Manager's (/data/pldmgr/payloads and its folders, or
// DSA_PAYLOADS=dir), the ps5_autoloader folders on /data and each /mnt drive,
// etaHEN's payloads folder and each /mnt drive's top folder. A file is replaced
// only when its SHA-256 is one GitHub lists for an older release's file.
// A Payload Manager slot's meta.json then gives the new version, checksum and
// download, and its file name moves to the new version where it carries the
// old one (unless autoload.txt names the file). Elsewhere names are kept:
// those loaders start files by name. On a computer the same folders are
// searched below $DSA_CONSOLE_ROOT.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

// One release's notes (Markdown, as written on GitHub).
struct ReleaseNote {
  std::string version;  // without the leading "v"
  std::string body;
};

struct UpdateStatus {
  // "checking", "none" (up to date), "available", "error" (check failed),
  // "downloading", "installing" (sending to the loader), "restarting",
  // "failed" (install failed; can be tried again)
  std::string state;
  bool checking = false;  // a check is running (a found update stays installable)
  std::string current;  // APP_VERSION
  std::string latest;   // newest release, without the leading "v"
  uint64_t got = 0, size = 0;  // download progress
  std::string error;
  // What changed in each version after this one up to `latest`, newest first.
  // Empty until they are read, or when GitHub could not be asked.
  std::vector<ReleaseNote> notes;
};

// Starts a check when none ran recently, or with `check` when the last one
// is over a minute old (the app was opened or brought back). Never blocks on
// the network.
UpdateStatus GetUpdateStatus(bool check = false);

// Starts downloading and installing the newer release. False (with `err`)
// when there is none or an install is already running.
bool StartUpdate(std::string* err);

// <0, 0, >0 like strcmp. Semver order; prerelease parts compare digit runs
// as numbers, so 1.0.0-beta10 is newer than 1.0.0-beta9.
int CompareVersions(const std::string& a, const std::string& b);
