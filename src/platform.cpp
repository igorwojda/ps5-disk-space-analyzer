// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform.h"

#if defined(__linux__)
#include <sys/vfs.h>  // statfs; FreeBSD (PS5) and macOS have it in sys/mount.h
#else
#include <sys/mount.h>
#endif
#include <sys/param.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include "exfat.h"
#include "games.h"
#include "launcher.h"
#include "scan_io.h"
#include "system.h"
#include "uninstall.h"

static bool ReadSpace(const std::string& path, uint64_t* total, uint64_t* free, struct statfs& sf) {
  if (statfs(path.c_str(), &sf) != 0) return false;
  *total = (uint64_t)sf.f_blocks * (uint64_t)sf.f_bsize;
  *free = (uint64_t)sf.f_bavail * (uint64_t)sf.f_bsize;
  return true;
}

bool QuerySpace(const std::string& path, uint64_t* total, uint64_t* free) {
  struct statfs sf;
  return ReadSpace(path, total, free, sf);
}

static bool IsDir(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

#if defined(__PROSPERO__)
namespace {

uint32_t Le16(const uint8_t* p) { return p[0] | p[1] << 8; }
uint32_t Le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// Raw disk reads must be sector aligned; 4 KiB covers 512 and 4096 byte sectors.
constexpr size_t kBlock = 4096;

bool ReadAt(int fd, uint64_t off, uint8_t* buf) {
  uint64_t base = off & ~(uint64_t)(kBlock - 1);
  uint8_t tmp[kBlock * 2];
  if (pread(fd, tmp, sizeof tmp, (off_t)base) != (ssize_t)sizeof tmp) return false;
  memcpy(buf, tmp + (off - base), kBlock);
  return true;
}

void AppendUtf8(std::string& out, uint32_t c) {
  if (c < 0x80) out += (char)c;
  else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 0x3F)); }
  else if (c < 0x10000) { out += (char)(0xE0 | c >> 12); out += (char)(0x80 | (c >> 6 & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
  else { out += (char)(0xF0 | c >> 18); out += (char)(0x80 | (c >> 12 & 0x3F)); out += (char)(0x80 | (c >> 6 & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
}

std::string Trim(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
  return s;
}

// exFAT: the label is a 0x83 entry in the root directory, UTF-16LE.
std::string ExfatLabel(int fd, const uint8_t* boot) {
  if (!ValidExfatShifts(boot[108], boot[109])) return "";
  uint32_t sector = 1u << boot[108], cluster = sector << boot[109];
  uint64_t heap = (uint64_t)Le32(boot + 88) * sector;
  uint32_t root = Le32(boot + 96);
  if (root < 2) return "";
  uint8_t dir[kBlock];
  if (!ReadAt(fd, heap + (uint64_t)(root - 2) * cluster, dir)) return "";
  for (size_t i = 0; i + 32 <= sizeof dir; i += 32) {
    const uint8_t* e = dir + i;
    if (e[0] == 0x00) break;
    if (e[0] != 0x83) continue;
    std::string out;
    for (int k = 0, n = e[1] > 11 ? 11 : e[1]; k < n; k++) {
      uint32_t c = Le16(e + 2 + k * 2);
      if (c >= 0xD800 && c < 0xDC00 && k + 1 < n) {
        uint32_t lo = Le16(e + 4 + k * 2);
        c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
        k++;
      }
      AppendUtf8(out, c);
    }
    return out;
  }
  return "";
}

// FAT32: the label is an entry with the volume ID attribute in the root
// directory; the copy in the boot sector is the fallback.
std::string Fat32Label(int fd, const uint8_t* boot) {
  uint32_t sector = Le16(boot + 11), per_cluster = boot[13];
  uint64_t data = (uint64_t)Le16(boot + 14) + (uint64_t)boot[16] * Le32(boot + 36);
  uint32_t root = Le32(boot + 44);
  uint8_t dir[kBlock];
  if (sector >= 512 && per_cluster && root >= 2 &&
      ReadAt(fd, (data + (uint64_t)(root - 2) * per_cluster) * sector, dir)) {
    for (size_t i = 0; i + 32 <= sizeof dir; i += 32) {
      const uint8_t* e = dir + i;
      if (e[0] == 0x00) break;
      if (e[0] == 0xE5 || (e[11] & 0x0F) == 0x0F || !(e[11] & 0x08)) continue;
      return Trim(std::string((const char*)e, 11));
    }
  }
  std::string s = Trim(std::string((const char*)boot + 71, 11));
  return s == "NO NAME" ? "" : s;
}

}  // namespace

// The name the drive shows on a computer, or "" when it has none or cannot be read.
// Reads the raw device under the mounted file system, so it runs once per
// drive plugged in (cached), never while the drive is being scanned.
static std::mutex g_label_mu;
static std::map<std::string, std::string> g_labels;  // "mount|device|fsid|blocks" -> label

static std::string VolumeLabel(const std::string& mount, const struct statfs& sf) {
  std::mutex& mu = g_label_mu;
  std::map<std::string, std::string>& cache = g_labels;
  if (strncmp(sf.f_mntfromname, "/dev/", 5) != 0) return "";
  char key[256];
  snprintf(key, sizeof key, "%s|%s|%d:%d|%llu", mount.c_str(), sf.f_mntfromname, sf.f_fsid.val[0],
           sf.f_fsid.val[1], (unsigned long long)sf.f_blocks);
  std::lock_guard<std::mutex> lock(mu);
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  auto read = TryLabelRead();
  if (!read) return "";  // Leave the cache empty for the next listing.
  Log("label: reading %s (%s on %s)", sf.f_mntfromname, sf.f_fstypename, mount.c_str());
  std::string label;
  int fd = open(sf.f_mntfromname, O_RDONLY);
  if (fd < 0) {
    Log("label: cannot open %s: %s", sf.f_mntfromname, strerror(errno));
  } else {
    uint8_t boot[kBlock];
    if (ReadAt(fd, 0, boot) && Le16(boot + 510) == 0xAA55) {
      if (memcmp(boot + 3, "EXFAT   ", 8) == 0) label = ExfatLabel(fd, boot);
      else if (memcmp(boot + 82, "FAT32   ", 8) == 0) label = Fat32Label(fd, boot);
    }
    close(fd);
    Log("label: %s is \"%s\"", sf.f_mntfromname, label.c_str());
  }
  cache[key] = label;
  return label;
}

// Forgets the labels of drives that are gone, so a drive renamed on a computer
// and plugged in again is read again. `mounts`: the USB mount points in use.
static void ForgetLabels(const std::vector<std::string>& mounts) {
  std::lock_guard<std::mutex> lock(g_label_mu);
  for (auto it = g_labels.begin(); it != g_labels.end();) {
    std::string mount = it->first.substr(0, it->first.find('|'));
    it = std::find(mounts.begin(), mounts.end(), mount) == mounts.end() ? g_labels.erase(it) : std::next(it);
  }
}

// Logs each drive's file system when the list of drives changes: which
// device, file system and size a bug report's drive was.
static void LogStorages(const std::vector<std::pair<Storage, struct statfs>>& list) {
  static std::mutex mu;
  static std::string last;
  std::string sig;
  for (auto& e : list) sig += e.first.path + "|" + e.second.f_mntfromname + "|" + e.second.f_fstypename + "\n";
  std::lock_guard<std::mutex> lock(mu);
  if (sig == last) return;
  last = sig;
  Log("drives: %zu", list.size());
  for (auto& e : list) {
    const struct statfs& sf = e.second;
    Log("drive %s: %s %s from %s, %llu of %llu bytes free, block %llu, flags 0x%llx, \"%s\"",
        e.first.path.c_str(), e.first.kind.c_str(), sf.f_fstypename, sf.f_mntfromname,
        (unsigned long long)e.first.free, (unsigned long long)e.first.total, (unsigned long long)sf.f_bsize,
        (unsigned long long)sf.f_flags, e.first.name.c_str());
  }
}
#endif

std::vector<Storage> ListStorages(const std::vector<std::string>& extra, const std::string& only) {
  std::vector<Storage> cand;
#if defined(__PROSPERO__)
  cand.push_back({"Internal storage", "/user", "internal"});
  // ext1 is the M.2 slot, ext0 USB extended storage (ShadowMountPlus
  // include/sm_usb.h, docs/api.md).
  cand.push_back({"M.2 SSD", "/mnt/ext1", "ext"});
  cand.push_back({"Extended storage", "/mnt/ext0", "ext"});
  for (int i = 0; i < 8; i++) {
    std::string p = "/mnt/usb" + std::to_string(i);
    cand.push_back({"USB drive " + std::to_string(i + 1), p, "usb"});
  }
  cand.push_back({"System partition", "/", "system"});
#else
  if (const char* home = std::getenv("HOME")) cand.push_back({"Home folder", home, "internal"});
  char cwd[MAXPATHLEN];
  if (getcwd(cwd, sizeof cwd)) cand.push_back({"Current folder", cwd, "folder"});
  cand.push_back({"Root", "/", "system"});
#endif
  for (auto& e : extra) {
    size_t slash = e.find_last_of('/');
    std::string name = slash == std::string::npos || slash + 1 == e.size() ? e : e.substr(slash + 1);
    cand.insert(cand.begin(), {name, e, "folder"});
  }

  std::vector<Storage> out;
#if defined(__PROSPERO__)
  std::vector<std::pair<Storage, struct statfs>> logged;
#endif
  for (auto& s : cand) {
    if (!only.empty() && s.path != only) continue;
    if (!IsDir(s.path)) continue;
    struct statfs sf;
    if (!ReadSpace(s.path, &s.total, &s.free, sf)) continue;
#if defined(__PROSPERO__)
    // An empty mount point (e.g. /mnt/usb3 with nothing plugged in) reports
    // the parent file system; skip anything that is not a mount root.
    if ((s.kind == "usb" || s.kind == "ext") && s.path != sf.f_mntonname) continue;
    if (only.empty() && s.kind == "usb") {
      std::string label = VolumeLabel(s.path, sf);
      if (!label.empty()) s.name = label;
    }
    logged.push_back({s, sf});
#endif
    out.push_back(s);
  }
#if defined(__PROSPERO__)
  if (!only.empty()) return out;  // A presence check cannot tell which other drives are gone.
  std::vector<std::string> usb;
  for (auto& s : out)
    if (s.kind == "usb") usb.push_back(s.path);
  ForgetLabels(usb);
  LogStorages(logged);
#endif
  return out;
}

uint64_t DiskBytes(const struct stat& st) {
  uint64_t alloc = (uint64_t)st.st_blocks * 512u;
  uint64_t size = (uint64_t)st.st_size;
#if defined(__PROSPERO__)
  // Installed PS5 games' app.pkg reports a fraction of its blocks (HITMAN 3:
  // 108 MB of 67.8 GB) though the whole file is on disk. The PS5 has no
  // sparse files worth knowing about, so the larger of the two is right.
  return alloc > size ? alloc : size;
#else
  // Allocated size is what a delete gives back (sparse files, compression);
  // fall back to the logical size on file systems that do not report blocks.
  return alloc ? alloc : size;
#endif
}

std::vector<std::string> SkipList() {
#if defined(__PROSPERO__)
  return {"/dev", "/proc", "/mnt/sandbox", "/mnt/proc"};
#else
  return {"/dev", "/proc", "/System/Volumes"};
#endif
}

static bool HasPrefix(const std::string& p, const char* dir) {
  size_t n = std::strlen(dir);
  return p.compare(0, n, dir) == 0 && (p.size() == n || p[n] == '/');
}

bool IsCanonicalPath(const std::string& p) {
  if (p.empty() || p[0] != '/') return false;
  if (p == "/") return true;
  if (p.back() == '/') return false;
  for (size_t pos = 1; pos <= p.size();) {
    size_t s = p.find('/', pos);
    if (s == std::string::npos) s = p.size();
    size_t len = s - pos;
    if (len == 0) return false;  // "//"
    if (p[pos] == '.' && (len == 1 || (len == 2 && p[pos + 1] == '.'))) return false;  // "." or ".."
    pos = s + 1;
  }
  return true;
}

bool IsProtected(const std::string& p) {
  // Never anything directly under the root, and never the root itself.
  if (p.empty() || p == "/") return true;
  // The checks below compare path text: /user//system or /user/./system
  // would pass them, though the file system reads them as /user/system.
  if (!IsCanonicalPath(p)) return true;
  if (p.find('/', 1) == std::string::npos) return true;

  static const char* always[] = {
#if defined(__PROSPERO__)
      "/system", "/system_ex", "/system_data", "/system_tmp", "/preinst", "/preinst2",
      "/update", "/dev", "/proc", "/mnt/sandbox", "/user/system", "/user/license",
      "/user/settings",
      // Trophy progress and account data: an offline console can't get it back.
      "/user/trophy", "/user/trophy2", "/user/np_uds",
#else
      "/System", "/bin", "/sbin", "/usr", "/dev", "/private/var/db", "/Library/Apple",
#endif
  };
  for (const char* a : always)
    if (HasPrefix(p, a)) return true;

#if defined(__PROSPERO__)
  // Volume roots and the top folders of the user partition.
  static const char* exact[] = {"/user/home", "/user/app", "/user/patch", "/user/appmeta",
                                "/user/addcont", "/user/av_contents", "/user/data",
                                "/data/homebrew", "/user/data/homebrew", "/mnt/ext0", "/mnt/ext1"};
  for (const char* e : exact)
    if (p == e) return true;
  // A user's profile folder (/user/home/10000000) is the profile itself, and
  // its trophy and account data can't be restored offline. What else is in it
  // (saves, caches) can go one folder at a time.
  if (p.compare(0, 11, "/user/home/") == 0) {
    size_t s = p.find('/', 11);
    if (s == std::string::npos) return true;
    size_t e = p.find('/', s + 1);
    std::string sub = p.substr(s + 1, e == std::string::npos ? std::string::npos : e - s - 1);
    if (sub.compare(0, 6, "trophy") == 0 || sub == "np_uds") return true;
  }
  if (p.compare(0, 8, "/mnt/usb") == 0 && p.find('/', 8) == std::string::npos) return true;
  // Folders holding installed games: deleting one whole would take the games
  // without telling the console or Playden. Games go one at a time.
  static const char* holders[] = {"/user/data/playden", "/user/data/playden/games", "/user/data/playden-games",
                                  "/data/playden", "/data/playden/games", "/data/playden-games"};
  for (const char* e : holders)
    if (p == e) return true;
  for (const char* m : {"/mnt/ext0", "/mnt/ext1"}) {
    std::string base = m;
    for (const char* sub : {"/user", "/user/app", "/user/patch", "/user/addcont", "/user/appmeta"})
      if (p == base + sub) return true;
  }
  if (p.compare(0, 5, "/mnt/") == 0) {
    size_t s = p.find('/', 5);
    if (s != std::string::npos && (p.compare(s, std::string::npos, "/playden") == 0 ||
                                   p.compare(s, std::string::npos, "/playden/games") == 0))
      return true;
  }
  // Playden itself: uninstalled from its own settings.
  if (HasPrefix(p, "/user/data/homebrew/FAKE77031") || HasPrefix(p, "/data/homebrew/FAKE77031") ||
      HasPrefix(p, "/user/app/FAKE77031"))
    return true;
  // This app itself, on any drive: removing it would end the running app.
  const std::string own = std::string("/" OWN_TITLE_ID);
  for (size_t at = p.find(own); at != std::string::npos; at = p.find(own, at + 1)) {
    size_t end = at + own.size();
    if (end == p.size() || p[end] == '/') return true;
  }
#else
  if (const char* home = std::getenv("HOME"))
    if (p == home) return true;
#endif
  return false;
}

namespace {
std::atomic<bool> g_saves_deletable{false};
}

bool SavesDeletable() { return g_saves_deletable.load(); }
void SetSavesDeletable(bool on) { g_saves_deletable = on; }

bool IsSaveName(const std::string& n) {
  std::string low;
  for (char c : n) low += (char)std::tolower((unsigned char)c);
  return low.compare(0, 8, "savedata") == 0 || low == "np_cloud_save";
}

bool IsSavePath(const std::string& raw) {
  // /data is how the console names /user/data.
  std::string p = HasPrefix(raw, "/data") ? "/user" + raw : raw;
  size_t pos = 0;
  while (pos < p.size()) {
    size_t s = p.find('/', pos);
    if (s == std::string::npos) s = p.size();
    if (s > pos && IsSaveName(p.substr(pos, s - pos))) return true;
    pos = s + 1;
  }
  const std::string& bottles = Console().playden_bottles;
  return !bottles.empty() && p.size() > bottles.size() + 1 && p.compare(0, bottles.size() + 1, bottles + "/") == 0;
}

bool IsLocked(const std::string& p) { return IsProtected(p) || (!SavesDeletable() && IsSavePath(p)); }

std::string DeleteWarning(const std::string& p) {
  std::string w = UninstallWarning(p);
  if (!w.empty()) return w;
  std::string runs = GameRunsFrom(p);
  if (!runs.empty())
    return IsAppTitle(runs) ? "The app runs from this. Deleting it breaks the app."
                            : "The game runs from this. Deleting it breaks the game.";
  // One game's saves (savedata_prospero/PPSA01325, PS4/SAVEDATA/<user>/CUSA00207).
  if (IsSavePath(p) && !EmbeddedGameId(p.substr(p.find_last_of('/') + 1)).empty())
    return SavesDeletable() ? "Game saves. Deleted saves can't be recovered."
                            : "Game saves. Protected: allow deleting saves in Settings.";
#if defined(__PROSPERO__)
  // Part of an installed game, here or on extended storage: the game itself
  // is uninstalled through the console (UninstallWarning), these are not.
  std::string q = p;
  for (const char* m : {"/mnt/ext0", "/mnt/ext1"})
    if (HasPrefix(q, m)) q = q.substr(std::strlen(m));
  // The title a folder of the console's is for: /user/app/PPSA01325/sce_sys → PPSA01325.
  auto title_in = [&](const std::string& dir) {
    size_t at = dir.size() + 1;
    return q.size() > at ? q.substr(at, q.find('/', at) - at) : std::string();
  };
  if (HasPrefix(q, "/user/app"))
    return IsAppTitle(title_in("/user/app"))
               ? "Deleting part of an app can stop it from starting. Delete the whole app to uninstall it."
               : "Deleting part of a game can stop it from starting. Delete the whole game to uninstall it.";
  // Updates and add-ons are uninstalled through the console too
  // (UninstallWarning), unless their game is gone: then nothing depends on them.
  if (HasPrefix(q, "/user/appmeta"))
    return IsAppTitle(title_in("/user/appmeta"))
               ? "The app's home screen info: its tile can lose its name or picture."
               : "The game's home screen info: its tile can lose its name or picture.";
  // Profile folders and their trophy data are protected (IsProtected): this
  // is a folder inside one.
  if (HasPrefix(p, "/user/home"))
    return SavesDeletable() ? "Part of a user profile: it can hold game saves. Trophies are kept."
                            : "Part of a user profile. Game saves and trophies are kept.";
#else
  (void)p;
#endif
  return "";
}
