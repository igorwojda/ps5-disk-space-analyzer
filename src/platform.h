// SPDX-License-Identifier: GPL-3.0-or-later
// Where to scan and what must never be deleted.
#pragma once

#include <sys/stat.h>

#include <cstdint>
#include <string>
#include <vector>

struct Storage {
  std::string name;    // "Internal storage"
  std::string path;    // "/user"
  std::string kind;    // icon: "internal", "usb", "ext", "system", "folder"
  uint64_t total = 0;
  uint64_t free = 0;
};

// Storages that exist right now, plus any extra paths given on the command line.
// With a path, check just that candidate for removal without reading labels.
std::vector<Storage> ListStorages(const std::vector<std::string>& extra, const std::string& only = "");

// Refresh free/total of one path. Returns false when it is not mounted.
bool QuerySpace(const std::string& path, uint64_t* total, uint64_t* free);

// Directories a scan never descends into (pseudo file systems, mirrors).
std::vector<std::string> SkipList();

// True for an absolute path with no empty, "." or ".." part and no trailing
// slash ("/" alone included): the one spelling path checks can compare.
bool IsCanonicalPath(const std::string& path);

// True when a path must not be selected for deletion. Any path that is not
// canonical (IsCanonicalPath) is.
bool IsProtected(const std::string& path);

// A game's saves: a save data folder (savedata, savedata_prospero, SAVEDATA
// in a USB backup, np_cloud_save, ...) or anything in one, or a Playden
// game's Windows folder, which holds its saves.
bool IsSaveName(const std::string& folder_name);
bool IsSavePath(const std::string& path);

// Whether the app may delete or move saves: the "deleteSaves" setting, off by
// default. Uninstalls through the console never touch saves either way.
bool SavesDeletable();
void SetSavesDeletable(bool on);

// IsProtected, or saves while they may not be deleted: never selected,
// deleted, moved or moved into.
bool IsLocked(const std::string& path);

// Non-empty when deleting `path` has a side effect worth a warning.
std::string DeleteWarning(const std::string& path);

// Space a file or folder takes on disk: what deleting it gives back.
uint64_t DiskBytes(const struct stat& st);
