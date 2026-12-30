// SPDX-License-Identifier: GPL-3.0-or-later
#include "cleanup.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <map>
#include <utility>

#include "game_dump/game_dump.h"
#include "platform.h"
#include "system.h"
#include "uninstall.h"

namespace {

const uint64_t kMiB = 1024 * 1024;
const uint64_t kLogMin = 10 * kMiB;      // smaller logs are not worth a row
const uint64_t kPartMin = 1 * kMiB;      // ... nor smaller unfinished files
const int64_t kPartAge = 24 * 3600;      // an upload may still be running before that
// ps5upload's own temporary files: an install still reads pkg_temp before that
// (ps5upload's computer app waits as long, engine/crates/ps5upload-core/src/health.rs).
const int64_t kTempAge = 60 * 60;
const int64_t kAvaAge = 7 * 24 * 3600;   // ps5upload resumes an upload until then
const int64_t kQuiet = 60 * 60;          // a file written since then may still be in use

std::string Lower(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (char c : s) o += (char)std::tolower((unsigned char)c);
  return o;
}

bool EndsWith(const std::string& s, const std::string& tail) {
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

std::string GameName(const std::string& id) {
  const auto& bases = Console().title_bases;
  GameInfo gi = LookupGame(id, bases.empty() ? "" : bases[0] + "/app/" + id);
  return gi.title.empty() ? id : gi.title;
}

// The size of the title's installed app.pkg on any drive, or 0 when it has
// none, or when one is a link: PS4Mount links app.pkg to the package the game
// runs from, wherever that is.
uint64_t InstalledAppSize(const std::string& id) {
  uint64_t best = 0;
  for (const std::string& b : Console().title_bases) {
    struct stat st;
    if (lstat((b + "/app/" + id + "/app.pkg").c_str(), &st) != 0) continue;
    if (S_ISLNK(st.st_mode)) return 0;
    if (S_ISREG(st.st_mode)) best = std::max<uint64_t>(best, (uint64_t)st.st_size);
  }
  return best;
}

bool SameFile(const std::string& p, const struct stat& want) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino;
}

// True when the title's installed app.pkg, patch.pkg or an add-on's ac.pkg is
// this very file, through a link (PS4Mount runs games from the package where
// it sits this way) or as a second name of it: deleting it would break the
// game, or free nothing.
bool InstalledFrom(const std::string& id, const struct stat& pkg) {
  for (const std::string& b : Console().title_bases) {
    if (SameFile(b + "/app/" + id + "/app.pkg", pkg) || SameFile(b + "/patch/" + id + "/patch.pkg", pkg)) return true;
    std::string dir = b + "/addcont/" + id;
    if (DIR* d = opendir(dir.c_str())) {
      bool same = false;
      while (struct dirent* e = readdir(d))
        if (e->d_name[0] != '.' && SameFile(dir + "/" + e->d_name + "/ac.pkg", pkg)) same = true;
      closedir(d);
      if (same) return true;
    }
  }
  return false;
}

// What a package name hints at when its header can't be read.
bool NamedLikeUpdate(const std::string& lower_name) {
  return Has(lower_name, "patch") || Has(lower_name, "update") || Has(lower_name, "-upd") || Has(lower_name, "_upd");
}

std::string ReadAt(int fd, uint64_t off, size_t n) {
  std::string s(n, '\0');
  size_t got = 0;
  while (got < n) {
    ssize_t r = pread(fd, &s[got], n - got, (off_t)(off + got));
    if (r <= 0) return "";
    got += (size_t)r;
  }
  return s;
}

uint32_t Be32(const std::string& s, size_t at) {
  return ((uint32_t)(uint8_t)s[at] << 24) | ((uint32_t)(uint8_t)s[at + 1] << 16) |
         ((uint32_t)(uint8_t)s[at + 2] << 8) | (uint32_t)(uint8_t)s[at + 3];
}
uint64_t Le64(const std::string& s, size_t at) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | (uint8_t)s[at + i];
  return v;
}

// A string value of a PARAM.SFO.
std::string SfoText(const std::string& sfo, const char* key) {
  if (sfo.size() < 0x14 || sfo.compare(0, 4, std::string("\0PSF", 4)) != 0) return "";
  auto le32 = [&](size_t at) {
    return (uint32_t)(uint8_t)sfo[at] | ((uint32_t)(uint8_t)sfo[at + 1] << 8) |
           ((uint32_t)(uint8_t)sfo[at + 2] << 16) | ((uint32_t)(uint8_t)sfo[at + 3] << 24);
  };
  size_t keys = le32(8), data = le32(12), cnt = le32(16);
  if (keys > sfo.size() || data > sfo.size() || cnt > 256 || 0x14 + cnt * 0x10 > sfo.size()) return "";
  size_t klen = std::strlen(key);
  for (size_t i = 0; i < cnt; i++) {
    size_t e = 0x14 + i * 0x10;
    size_t ko = keys + ((uint8_t)sfo[e] | ((uint8_t)sfo[e + 1] << 8));
    size_t len = le32(e + 4), d = data + le32(e + 12);
    if (ko + klen + 1 > sfo.size() || d > sfo.size() || len > sfo.size() - d) continue;
    if (sfo.compare(ko, klen, key) != 0 || sfo[ko + klen] != 0) continue;
    std::string v = sfo.substr(d, len);
    return v.substr(0, v.find('\0'));
  }
  return "";
}

// The first "key":"value" of a JSON text.
std::string JsonValue(const std::string& js, const char* key) {
  std::string k = std::string("\"") + key + "\"";
  size_t p = js.find(k);
  if (p == std::string::npos) return "";
  p = js.find(':', p + k.size());
  if (p == std::string::npos) return "";
  p = js.find('"', p);
  if (p == std::string::npos) return "";
  size_t e = js.find('"', p + 1);
  return e == std::string::npos ? "" : js.substr(p + 1, e - p - 1);
}

// Compares dotted versions by number ("01.04" < "01.10"): -1, 0, 1, or -2 when either is not one.
int VersionCmp(const std::string& a, const std::string& b) {
  if (a.empty() || b.empty()) return -2;
  size_t i = 0, j = 0;
  while (true) {
    unsigned long x = 0, y = 0;
    size_t di = 0, dj = 0;
    while (i < a.size() && std::isdigit((unsigned char)a[i])) x = x * 10 + (unsigned long)(a[i++] - '0'), di++;
    while (j < b.size() && std::isdigit((unsigned char)b[j])) y = y * 10 + (unsigned long)(b[j++] - '0'), dj++;
    if ((i < a.size() && a[i] != '.') || (j < b.size() && b[j] != '.') || !di || !dj) return -2;
    if (x != y) return x < y ? -1 : 1;
    if (i >= a.size() && j >= b.size()) return 0;
    if (i < a.size()) i++;
    if (j < b.size()) j++;
    if (i >= a.size() && j >= b.size()) return 0;
  }
}

// A game's name for matching its PS4 and PS5 versions: letters and digits only,
// without a trailing "PS4" / "PS5". "" (matches nothing) when the title has any
// non-ASCII character or no letter is left: dropping those characters would shrink
// a Japanese or Korean title to "", its digits or a stray "XI", and unrelated games
// would match.
std::string MatchName(const std::string& title) {
  std::string o;
  for (char c : title) {
    if ((unsigned char)c >= 0x80) return "";
    if (std::isalnum((unsigned char)c)) o += (char)std::tolower((unsigned char)c);
  }
  for (const char* tail : {"ps4", "ps5"})
    if (EndsWith(o, tail) && o.size() > 3) o.resize(o.size() - 3);
  for (char c : o)
    if (std::isalpha((unsigned char)c)) return o;
  return "";
}

// download0.dat of these must stay: the YouTube app's is the Y2JB jailbreak,
// PS5LM Plus keeps its own storage in it (and makes it again).
bool KeepDownloads(const std::string& id) {
  return id == "PPSA01650" || id == "PPSA01651" || id == "PPSA01652" || id == "PPSA99581";
}

// What a package's header says (the layout as ps5upload's cleanup_rules.c reads it).
struct PkgInfo {
  std::string content;  // EP0700-PPSA24913_00-ACECOMBAT8000000
  std::string title;    // PPSA24913
  std::string version;  // contentVersion (PS5) or APP_VER (PS4), "" unknown
  char kind = 0;        // 'b' game, 'p' update, 'd' add-on, 'l' license only, 0 unknown
};

PkgInfo ReadPkgInfo(const std::string& path, uint64_t size) {
  PkgInfo pi;
  int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return pi;
  std::string head = size >= 0xA0 ? ReadAt(fd, 0, 0xA0) : "";
  uint64_t base = 0;
  std::string cnt;
  if (head.size() == 0xA0 && Be32(head, 0) == 0x7F464948u) {  // "\x7FFIH": the PS5 container
    base = Le64(head, 0x58);
    if (base && base < size && size - base >= 0xA0) cnt = ReadAt(fd, base, 0xA0);
  } else if (head.size() == 0xA0) {
    cnt = head;
  }
  if (cnt.size() == 0xA0 && Be32(cnt, 0) == 0x7F434E54u) {  // "\x7FCNT"
    std::string cid = cnt.substr(0x40, 36);
    cid = cid.substr(0, cid.find('\0'));
    std::string id = cid.size() >= 20 && cid[6] == '-' && cid[16] == '_' ? cid.substr(7, 9) : "";
    if (EmbeddedGameId(id) == id && !id.empty()) {
      pi.content = cid;
      pi.title = id;
      uint32_t type = Be32(cnt, 0x74), flags = Be32(cnt, 0x78);
      // Content types (LibOrbisPkg Enums.cs, LibProsperoPKG): 0x1A game or
      // update, 0x1B add-on, 0x1C add-on license without data; PS5: 0x20 game,
      // 0x21 add-on, 0x22 add-on license without data. 0x26 as ps5upload reads it.
      if (type == 0x1B || type == 0x21) pi.kind = 'd';
      else if (type == 0x1C || type == 0x22) pi.kind = 'l';
      else if (flags & 0x40100000u) pi.kind = 'p';
      else if (type == 0x1A || type == 0x20 || type == 0x26) pi.kind = 'b';
      uint32_t entries = Be32(cnt, 0x10), table = Be32(cnt, 0x18);
      if (entries && entries <= 1024 && base + table + (uint64_t)entries * 0x20 <= size) {
        std::string t = ReadAt(fd, base + table, (size_t)entries * 0x20);
        uint32_t sfo_off = 0, sfo_sz = 0, js_off = 0, js_sz = 0;
        for (uint32_t i = 0; i < entries && !t.empty(); i++) {
          uint32_t eid = Be32(t, i * 0x20);
          if (eid == 0x1000) sfo_off = Be32(t, i * 0x20 + 0x10), sfo_sz = Be32(t, i * 0x20 + 0x14);
          if (eid == 0x2000) js_off = Be32(t, i * 0x20 + 0x10), js_sz = Be32(t, i * 0x20 + 0x14);
        }
        if (js_sz && js_sz <= 65536 && base + js_off + js_sz <= size) {
          std::string js = ReadAt(fd, base + js_off, js_sz);
          pi.version = JsonValue(js, "contentVersion");
          if (pi.version.empty()) pi.version = JsonValue(js, "masterVersion");
        }
        if (pi.version.empty() && sfo_sz && sfo_sz <= 65536 && base + sfo_off + sfo_sz <= size)
          pi.version = SfoText(ReadAt(fd, base + sfo_off, sfo_sz), "APP_VER");
      }
    }
  }
  close(fd);
  return pi;
}

// The console's root: "" on the PS5, $DSA_CONSOLE_ROOT on a computer.
std::string ConsoleRoot() {
  const auto& b = Console().title_bases;
  return b.empty() || !EndsWith(b[0], "/user") ? "" : b[0].substr(0, b[0].size() - 5);
}

// /data is how the console names /user/data.
std::string DataPath(const std::string& root, std::string p) {
  if (p.compare(0, 5, "/data") == 0 && (p.size() == 5 || p[5] == '/')) p = "/user" + p;
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  return root + p;
}

// The folders Kraken Mount (a payload that runs games from .pkg files and game
// folders where they sit) scans, one level deep: its config.toml's scanpath
// lines, else its default roots. Empty when it never ran here (no
// /data/krakenmount). What sits directly in one of them IS a game.
std::set<std::string> KrakenRoots() {
  std::set<std::string> out;
  std::string root = ConsoleRoot();
  struct stat st;
  if (stat(DataPath(root, "/data/krakenmount").c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return out;
  std::string toml;
  int fd = open(DataPath(root, "/data/krakenmount/config.toml").c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd >= 0) {
    char buf[4096];
    ssize_t n;
    while (toml.size() < 65536 && (n = read(fd, buf, sizeof buf)) > 0) toml.append(buf, (size_t)n);
    close(fd);
  }
  size_t at = 0;
  while (at < toml.size()) {
    size_t end = toml.find('\n', at);
    if (end == std::string::npos) end = toml.size();
    std::string line = toml.substr(at, end - at);
    at = end + 1;
    size_t k = line.find_first_not_of(" \t");
    if (k == std::string::npos || line.compare(k, 8, "scanpath") != 0) continue;
    size_t eq = line.find('=', k + 8);
    if (eq == std::string::npos || line.find_first_not_of(" \t", k + 8) != eq) continue;
    std::string v = line.substr(eq + 1);
    size_t hash = v.find(" #");
    if (hash != std::string::npos) v.resize(hash);
    size_t pos = 0;
    while (pos <= v.size()) {
      size_t comma = v.find(',', pos);
      if (comma == std::string::npos) comma = v.size();
      std::string part = v.substr(pos, comma - pos);
      pos = comma + 1;
      size_t a = part.find_first_not_of(" \t\r[]\"'"), b = part.find_last_not_of(" \t\r[]\"'");
      if (a == std::string::npos) continue;
      part = part.substr(a, b - a + 1);
      if (!part.empty() && part[0] == '/') out.insert(DataPath(root, part));
    }
  }
  if (!out.empty()) return out;
  for (const char* d : {"/data/homebrew", "/data/etaHEN/games"}) out.insert(DataPath(root, d));
  std::vector<std::string> drives = {"/mnt/ext0", "/mnt/ext1"};
  for (int i = 0; i < 8; i++) drives.push_back("/mnt/usb" + std::to_string(i));
  for (const std::string& d : drives)
    for (const char* sub : {"", "/homebrew", "/etaHEN/games"}) out.insert(root + d + sub);
  return out;
}

// Playden's list of installs, or "" when there is no console layout.
std::string PlaydenListFile() {
  const std::string& bottles = Console().playden_bottles;  // <data>/playden/games
  return bottles.empty() ? "" : bottles.substr(0, bottles.find_last_of('/')) + "/runtime-state/installs.json";
}

// A file or folder as it is now, to tell later whether it changed; for a link,
// what it leads to as well. Lowers `until` when it was written just now: a
// drive that keeps whole seconds would not show another write in the same one.
std::string StatText(const std::string& path, int64_t now, int64_t* until) {
  std::string o;
  struct stat st;
  for (bool follow : {false, true}) {
    if ((follow ? stat(path.c_str(), &st) : lstat(path.c_str(), &st)) != 0) return o + "!" + std::to_string(errno);
#if defined(__APPLE__)
    const struct timespec &m = st.st_mtimespec, &c = st.st_ctimespec;
#else
    const struct timespec &m = st.st_mtim, &c = st.st_ctim;
#endif
    for (uint64_t v : {(uint64_t)st.st_dev, (uint64_t)st.st_ino, (uint64_t)st.st_mode, (uint64_t)st.st_size,
                       (uint64_t)m.tv_sec, (uint64_t)m.tv_nsec, (uint64_t)c.tv_sec, (uint64_t)c.tv_nsec})
      o += std::to_string(v) + ",";
    for (int64_t t : {(int64_t)m.tv_sec, (int64_t)c.tv_sec})
      if (t <= now && now - t <= 2) *until = std::min(*until, now + 3);
    if (!S_ISLNK(st.st_mode)) break;
  }
  return o;
}

std::vector<std::string> Entries(const std::string& dir) {
  std::vector<std::string> out;
  if (DIR* d = opendir(dir.c_str())) {
    while (struct dirent* e = readdir(d))
      if (e->d_name[0] != '.') out.push_back(e->d_name);
    closedir(d);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// Everything outside the tree the rules look at: installed titles, updates
// and add-ons, the files games run from, Kraken Mount's and Playden's lists,
// and the games' own names (Finder::Duplicates).
std::string OutsideState(const std::vector<GameTotal>& games, int64_t now, int64_t* until) {
  std::string o;
  auto add = [&](const std::string& p) { o += p + "=" + StatText(p, now, until) + "\n"; };
  std::vector<std::string> bases = Console().title_bases;
#if defined(__PROSPERO__)
  if (bases.empty()) bases.push_back("/user");
#endif
  for (const std::string& b : bases) {
    for (const char* kind : {"/app", "/patch", "/addcont"}) add(b + kind);
    for (const std::string& id : Entries(b + "/app"))
      for (const char* f : {"", "/app.pkg", "/mount.lnk", "/mount_img.lnk"}) add(b + "/app/" + id + f);
    for (const std::string& id : Entries(b + "/patch"))
      for (const char* f : {"", "/patch.pkg"}) add(b + "/patch/" + id + f);
    for (const std::string& id : Entries(b + "/addcont")) {
      add(b + "/addcont/" + id);
      for (const std::string& label : Entries(b + "/addcont/" + id))
        for (const char* f : {"", "/ac.pkg"}) add(b + "/addcont/" + id + "/" + label + f);
    }
  }
  std::string root = ConsoleRoot();
  for (const char* d : {"/mnt/ext0", "/mnt/ext1"}) {
    std::string app = root + d + "/ps5/user/app";
    add(app);
    for (const std::string& id : Entries(app)) add(app + "/" + id);
  }
  add(DataPath(root, "/data/krakenmount"));
  add(DataPath(root, "/data/krakenmount/config.toml"));
  std::string playden = PlaydenListFile();
  if (!playden.empty()) add(playden);
  for (const GameTotal& gt : games) {
    if (gt.id.compare(0, 4, "PPSA") != 0 && gt.id.compare(0, 4, "CUSA") != 0) continue;
    GameInfo gi = LookupGame(gt.id, gt.parts.empty() ? "" : gt.parts[0].path);
    if (!gi.online && !gi.title.empty()) o += gt.id + "=" + gi.kind + ":" + gi.title + "\n";
  }
  return o;
}

class Finder {
 public:
  Finder(const std::vector<GameTotal>& games, const PlaydenLibrary& playden, CleanupInputs* inputs)
      : games_(games), playden_(playden), installed_(playden.titles), inputs_(*inputs), now_(time(nullptr)),
        kraken_(KrakenRoots()) {
    for (const std::string& b : Console().title_bases) bases_.push_back(b);
#if defined(__PROSPERO__)
    if (bases_.empty()) bases_.push_back("/user");
#endif
    // Every folder a game runs from (its app folder's mount.lnk).
    for (const std::string& b : bases_) {
      DIR* d = opendir((b + "/app").c_str());
      if (!d) continue;
      while (dirent* e = readdir(d))
        if (e->d_name[0] != '.')
          for (const std::string& src : GameSources(e->d_name)) runs_from_.insert(src);
      closedir(d);
    }
  }

  void Walk(Node* n, const std::string& path) {
    if (n->isMount || out_.size() >= 500) return;
    // Saves never, even when the settings allow deleting them.
    if (n->parent && IsSavePath(path)) return;
    // A locked folder is never listed itself, but what is in it may be: /user/data,
    // homebrew and /user/patch are locked only as a whole. Inside a locked
    // location (/system, this app) everything is locked, so nothing is listed.
    if (n->parent && IsLocked(path)) {
      if (n->isDir)
        for (Node* c : n->children) Walk(c, path + "/" + c->name);
      return;
    }
    std::string parent = path.substr(0, path.find_last_of('/'));
    if (EndsWith(parent, "/homebrew")) {
      std::string id = EmbeddedGameId(n->name);
      // Only games: a game and its update or add-on side by side are not two copies.
      if (!id.empty() && n->name.compare(0, 9, id) == 0 && HomebrewKind(n, path) == 'b')
        homebrew_[id].push_back({n, path});
    }
    // Kraken Mount runs these games where they sit: never listed, never looked into.
    if (kraken_.count(parent) && (n->isDir || EndsWith(Lower(n->name), ".pkg"))) return;
    if (!n->isDir) {
      File(n, path);
      return;
    }
    if (n->parent && Folder(n, path)) return;
    // A game's own folder: whatever its files are named (effects.part,
    // engine.log), they are the game's data.
    if (n->parent && GameFolder(n, path)) return;
    for (Node* c : n->children) Walk(c, path == "/" ? "/" + c->name : path + "/" + c->name);
  }

  void Duplicates(Node* root) {
    // PS5 games installed, by name.
    std::map<std::string, std::string> ps5;
    for (const GameTotal& gt : games_) {
      if (gt.id.compare(0, 4, "PPSA") != 0 || !TitleListed(gt.id)) continue;
      GameInfo gi = LookupGame(gt.id, gt.parts.empty() ? "" : gt.parts[0].path);
      if (gi.title.empty() || gi.online || gi.kind != "game") continue;
      std::string name = MatchName(gi.title);
      if (!name.empty()) ps5.emplace(name, gt.id);
    }
    for (const GameTotal& gt : games_) {
      if (gt.id.compare(0, 4, "CUSA") != 0) continue;
      GameInfo gi = LookupGame(gt.id, gt.parts.empty() ? "" : gt.parts[0].path);
      // Only by the game's own name: an online one may be spelled differently.
      if (gi.title.empty() || gi.online || gi.kind != "game") continue;
      std::string name = MatchName(gi.title);
      if (name.empty()) continue;
      auto it = ps5.find(name);
      if (it == ps5.end()) continue;
      for (const GamePart& part : gt.parts) {
        if (part.category != "Game") continue;
        Node* n = Find(root, part.path);
        if (!n || IsLocked(part.path) || IsSavePath(part.path)) continue;
        // By name only: a remake can share the name (Resident Evil 4, Until
        // Dawn), and some games take saves only from their installed PS4
        // version (Marvel's Avengers, Final Fantasy VII Remake).
        Add(n, false,
            std::string("PS4 version: a PS5 game named the same, ") + kGameNameMark +
                ", is installed too. Check it is the same game and your saves have moved. Saves stay.",
            gt.id, it->second);
      }
    }
  }

  // The same game twice directly in homebrew (two dumps, or a dump and a
  // package). The copy the game runs from (its mount.lnk or mount_img.lnk) is
  // never listed.
  void HomebrewTwice() {
    for (const auto& kv : homebrew_) {
      if (kv.second.size() < 2) continue;
      std::string runs;
      for (const auto& e : kv.second)
        if (!GameRunsFrom(e.second).empty()) runs = e.second;
      for (const auto& e : kv.second) {
        if (e.second == runs) continue;
        Add(e.first, false,
            runs.empty() ? "The same game is in homebrew more than once: keep one"
                         : "The game runs from another copy of it in homebrew: check this one is not needed",
            kv.first);
      }
    }
  }

  std::vector<CleanItem> Take() {
    std::stable_sort(out_.begin(), out_.end(), [](const CleanItem& a, const CleanItem& b) {
      if (a.safe != b.safe) return a.safe;
      return a.node->size > b.node->size;
    });
    return std::move(out_);
  }

 private:
  // What an entry directly in homebrew is: 'b' a game (a folder, a package or a
  // disk image), 'p' an update, 'd' an add-on, 'l' a license, 0 anything else;
  // a package by its header, the others by name. 0 is also a part of a split
  // package (x.pkg.part1, or x_1.pkg, which has no header) and a file kept
  // beside a game (x.txt): neither is a copy of the game.
  char HomebrewKind(const Node* n, const std::string& path) {
    std::string low = Lower(n->name);
    if (!n->isDir && !IsDumpName(n->name)) return 0;
    if (!n->isDir && EndsWith(low, ".pkg")) {
      Reads(path);
      struct stat st;
      return stat(path.c_str(), &st) == 0 ? ReadPkgInfo(path, (uint64_t)st.st_size).kind : 0;
    }
    if (NamedLikeUpdate(low)) return 'p';
    if (Has(low, "dlc") || Has(low, "addon") || Has(low, "add-on") || Has(low, "addcont")) return 'd';
    return 'b';
  }

  // named: the title ID whose name stands at kGameNameMark in the reason.
  void Add(Node* n, bool safe, const std::string& reason, const std::string& title = "",
           const std::string& named = "") {
    for (const CleanItem& c : out_)
      if (c.node == n) return;
    out_.push_back({n, safe, reason, title, named});
  }

  // A package in the tree about to be read: the result holds while it stays as it is.
  void Reads(const std::string& path) { inputs_.files.emplace(path, StatText(path, now_, &inputs_.until)); }

  // The result can be different from `t` on.
  void Until(int64_t t) { inputs_.until = std::min(inputs_.until, t); }

  // Every comparison with the clock goes through these three, so the result
  // is worked out again when one of them would say something else.
  bool Past(int64_t t, int64_t age) {
    if (now_ - t > age) return true;
    Until(t + age + 1);
    return false;
  }
  bool Lately(int64_t t) {
    if (now_ - t >= kQuiet) return false;
    Until(t + kQuiet);
    return true;
  }
  std::string Ago(int64_t t) {
    int64_t d = (now_ - t) / 86400;
    if (d < 1) {
      int64_t h = (now_ - t) / 3600;
      Until(t + (h + 1) * 3600);
      return h < 2 ? "an hour" : std::to_string(h) + " hours";
    }
    Until(t + (d + 1) * 86400);
    if (d < 2) return "a day";
    return std::to_string(d) + " days";
  }

  // <base>/<kind>/<ID> for one of the title bases, else "".
  std::string TitleFolder(const std::string& path, const char* kind) {
    for (const std::string& b : bases_) {
      std::string dir = b + "/" + kind + "/";
      if (path.compare(0, dir.size(), dir) != 0) continue;
      std::string id = path.substr(dir.size());
      if (id.find('/') == std::string::npos && EmbeddedGameId(id) == id) return id;
    }
    return "";
  }

  // /user/playgo/{app,patch,addcont}/<content ID>: its title ID, else "".
  std::string PlaygoTitle(const std::string& path) {
    for (const std::string& b : bases_)
      for (const char* kind : {"/playgo/app/", "/playgo/patch/", "/playgo/addcont/"}) {
        std::string dir = b + kind;
        if (path.compare(0, dir.size(), dir) != 0) continue;
        std::string cid = path.substr(dir.size());
        if (cid.find('/') != std::string::npos || cid.size() < 20 || cid[6] != '-' || cid[16] != '_') return "";
        std::string id = cid.substr(7, 9);
        return EmbeddedGameId(id) == id ? id : "";
      }
    return "";
  }

  bool UnderTitles(const std::string& path) {
    for (const std::string& b : bases_) {
      std::string app = b + "/app";
      if (path == app || path.compare(0, app.size() + 1, app + "/") == 0) return true;
      // appmeta/<ID> and playgo/{app,patch,addcont}/<content ID> are looked at
      // one at a time (Folder); anything else in them is not.
      std::string meta = b + "/appmeta/", go = b + "/playgo/";
      if (path.compare(0, meta.size(), meta) == 0) return true;
      if (path.compare(0, go.size(), go) == 0) {
        std::string rest = path.substr(go.size());
        if (rest != "app" && rest != "patch" && rest != "addcont") return true;
      }
    }
    return false;
  }

  // The game is on the console: its app folder on any drive (also where some
  // loaders keep it on an extended drive, <drive>/ps5/user/app, as Kraken
  // Mount's installed.rs looks for it), or Playden has it ready.
  bool Installed(const std::string& id) {
    if (TitleListed(id) || installed_.count(id)) return true;
    std::string root = ConsoleRoot();
    for (const char* d : {"/mnt/ext0", "/mnt/ext1"}) {
      struct stat st;
      if (lstat((root + d + "/ps5/user/app/" + id).c_str(), &st) == 0) return true;
    }
    return false;
  }

  // True when the file at <base><rel> on any drive was written in the last
  // hour: an install may still be writing it.
  bool WrittenLately(const std::string& rel) {
    for (const std::string& b : bases_) {
      struct stat st;
      if (lstat((b + rel).c_str(), &st) == 0 && Lately((int64_t)st.st_mtime)) return true;
    }
    return false;
  }

  // A folder listed whole, or one never looked into. True: do not go inside.
  bool Folder(Node* n, const std::string& path) {
    std::string id;
    if (!(id = TitleFolder(path, "patch")).empty()) {
      if (!Installed(id)) Add(n, false, "Update of a game that is not installed", id);
      return true;
    }
    if (!(id = TitleFolder(path, "addcont")).empty()) {
      if (!Installed(id)) Add(n, false, "Add-ons of a game that is not installed", id);
      return true;
    }
    if (!(id = TitleFolder(path, "download")).empty()) {
      if (!KeepDownloads(id) && !Installed(id) && n->size >= kMiB)
        Add(n, false, "Download data of a game that is not installed", id);
      return true;
    }
    if (!(id = TitleFolder(path, "appmeta")).empty()) {
      if (!Installed(id)) Add(n, false, "Home screen info of a game that is not installed", id);
      return true;
    }
    if (!(id = PlaygoTitle(path)).empty()) {
      if (!Installed(id)) Add(n, false, "Install data of a game that is not installed", id);
      return true;
    }
    if (UnderTitles(path)) return true;  // installed titles: their own tabs handle them
    if (EndsWith(path, "/ps5upload/pkg_temp") || EndsWith(path, "/ps5upload/tests")) {
      for (Node* c : n->children)
        if (c->mtime > 0 && Past(c->mtime, kTempAge))
          Add(c, true, "ps5upload temporary file, untouched for " + Ago(c->mtime));
      return true;
    }
    if (Playden(n, path)) return true;
    // Backports ShadowMountPlus applies when the game starts.
    if (EndsWith(path, "/homebrew/backports")) return true;
    // PS5-CoreDump-Dumper: only its coredumps folder. Its log, its lock
    // (held while it runs) and its runs (recordings) stay.
    if (EndsWith(path, "/data/ps5-coredump-dumper")) {
      for (Node* c : n->children)
        if (c->isDir && c->name == "coredumps" && c->size) Add(c, true, "Crash dumps saved by the core dump payload");
      return true;
    }
    return false;
  }

  // A folder a game runs from (mount.lnk), or a game dump (its sce_sys, or eboot.bin).
  bool GameFolder(const Node* n, const std::string& path) {
    if (runs_from_.count(UserPath(path))) return true;
    for (const Node* c : n->children)
      if ((c->isDir && c->name == "sce_sys") || (!c->isDir && Lower(c->name) == "eboot.bin")) return true;
    return false;
  }

  static bool HasChild(const Node* n, const char* name) {
    for (const Node* c : n->children)
      if (c->name == name) return true;
    return false;
  }

  // Playden's folders: each game's files, and its staging. True: not looked into.
  bool Playden(Node* n, const std::string& path) {
    const ConsoleLayout& l = Console();
    std::string parent = path.substr(0, path.find_last_of('/'));
    if (std::find(l.playden_games.begin(), l.playden_games.end(), parent) != l.playden_games.end()) {
      if (n->name.empty() || n->name[0] == '.') return true;  // Playden's own lists
      auto old = [&] { return n->mtime > 0 && Past(n->mtime, kPartAge); };
      if (HasChild(n, ".playden-download")) {
        if (old()) Add(n, false, "Unfinished Playden download, untouched for " + Ago(n->mtime));
        return true;
      }
      std::string install = PlaydenInstallId(n->name);
      bool listed = playden_.paths.count(path) || playden_.known.count(install) ||
                    HasChild(n, ".playden-install.json");
      if (playden_.read && !listed && !install.empty() && n->size >= kMiB && old())
        Add(n, false, "Playden game files that Playden does not list as installed");
      return true;
    }
    if (std::find(l.playden_games.begin(), l.playden_games.end(), path) != l.playden_games.end()) return false;
    if (!l.playden_bottles.empty()) {
      std::string staging = l.playden_bottles.substr(0, l.playden_bottles.find_last_of('/')) + "/staging";
      if (parent == staging) {
        // staging/title-<install id>, staging/bottle-<install id> (package_installer.cpp).
        for (const char* pre : {"title-", "bottle-"})
          if (n->name.compare(0, std::strlen(pre), pre) == 0 && playden_.busy.count(n->name.substr(std::strlen(pre))))
            return true;
        if (n->size && n->mtime > 0 && Past(n->mtime, kPartAge))
          Add(n, false, "Left from an earlier Playden install, untouched for " + Ago(n->mtime));
        return true;
      }
    }
    return false;
  }

  void File(Node* n, const std::string& path) {
    std::string name = Lower(n->name);
    if (EndsWith(name, ".pkg")) {
      Package(n, path, name);
      return;
    }
    if (EndsWith(name, ".pup") && path.find("/homebrew/") == std::string::npos) {
      Add(n, false, "System software update file: the console can install it from here");
      return;
    }
    auto old = [&] { return n->size >= kPartMin && n->mtime > 0 && Past(n->mtime, kPartAge); };
    // ps5upload resumes an upload from x.ava-part for 7 days, then clears it itself (its API.md, FAQ.md).
    if (EndsWith(name, ".ava-part")) {
      if (n->size >= kPartMin && n->mtime > 0 && Past(n->mtime, kAvaAge))
        Add(n, true, "Unfinished ps5upload upload, untouched for " + Ago(n->mtime));
      return;
    }
    // Exact tails: split packages (x.pkg.part0, x.pkg.part1) are whole files.
    for (const char* tail : {".pkg.part", ".part", ".ferry-part", ".crdownload"}) {
      if (!EndsWith(name, tail)) continue;
      if (old()) Add(n, true, "Unfinished transfer, untouched for " + Ago(n->mtime));
      return;
    }
    // ps5upload resumes a link download from x.partial while x.partial.json is
    // next to it, and keeps an unchecked x.pkg.partial, which can be whole.
    if (EndsWith(name, ".partial")) {
      if (!(n->parent && HasChild(n->parent, (n->name + ".json").c_str())) && old())
        Add(n, false, "Unfinished download, untouched for " + Ago(n->mtime) + ": check you will not finish it");
      return;
    }
    // Any program can name its working files so: not safe without knowing which.
    if (EndsWith(name, ".tmp")) {
      if (old()) Add(n, false, "Temporary file, untouched for " + Ago(n->mtime));
      return;
    }
    if (EndsWith(name, ".prosperodmp")) {
      Add(n, true, "Crash dump");
      return;
    }
    // app.log, debug.log.1, events.log.old
    std::string base = name;
    for (const char* tail : {".old", ".bak"})
      if (EndsWith(base, tail)) base.resize(base.size() - std::string(tail).size());
    size_t dot = base.rfind('.');
    if (dot != std::string::npos && dot + 1 < base.size() &&
        std::all_of(base.begin() + dot + 1, base.end(), [](char c) { return c >= '0' && c <= '9'; }))
      base.resize(dot);
    if (!EndsWith(base, ".log") || n->size < kLogMin) return;
    // 000123.log is a LevelDB or RocksDB database's own data, not a log.
    std::string stem = base.substr(0, base.size() - 4);
    if (!stem.empty() && std::all_of(stem.begin(), stem.end(), [](char c) { return c >= '0' && c <= '9'; })) return;
    // A log still open: deleting it frees the space only when the program
    // writing it closes it (unlink(2)).
    if (n->mtime > 0 && Lately(n->mtime))
      Add(n, false, "Log file, written in the last hour: its space may come back only when the app writing it stops");
    else
      Add(n, true, "Log file");
  }

  // A package's installed counterpart, from its header: the game, its update
  // (same version or newer) or the add-on. On a USB or extended drive a package
  // collection is usually kept on purpose: listed to check, never as safe.
  void Package(Node* n, const std::string& path, const std::string& lower) {
    Reads(path);
    struct stat st;
    bool have_st = stat(path.c_str(), &st) == 0;
    uint64_t len = have_st ? (uint64_t)st.st_size : n->size;
    PkgInfo pi = ReadPkgInfo(path, len);
    std::string id = pi.title;
    if (id.empty()) id = EmbeddedGameId(n->name);
    for (Node* a = n->parent; id.empty() && a && a->parent; a = a->parent) id = EmbeddedGameId(a->name);
    if (id.empty()) return;
    // An installed game, update or add-on that is this file: never listed.
    if (!have_st || InstalledFrom(id, st)) return;
    // A license without data, or a kind the header does not tell: nothing to
    // compare it with, so not guessed from the name.
    if (pi.kind == 'l' || (!pi.title.empty() && !pi.kind)) return;
    char kind = pi.kind ? pi.kind : NamedLikeUpdate(lower) ? 'p' : 'b';
    const std::string game(1, kGameNameMark);  // its name is filled in when shown
    std::string ver = pi.version.empty() ? "" : " v" + pi.version;
    bool internal = false;
    for (const std::string& b : bases_)
      if (!b.empty() && path.compare(0, b.size() + 1, b + "/") == 0 && b.find("/mnt/") == std::string::npos)
        internal = true;
    // installed: the installed file it stands for, below a title base.
    // Directly in a folder game loaders scan: some (Kraken Mount and
    // ShadowMountPlus forks such as UniMount) run packages from there, even
    // when Kraken Mount's own folder is not on this console.
    std::string dir = path.substr(0, path.find_last_of('/'));
    bool loader = false;
    for (const char* d : {"/data/homebrew", "/data/etaHEN/games"})
      if (dir == DataPath(ConsoleRoot(), d)) loader = true;
    auto add = [&](bool safe, const std::string& why, const std::string& installed) {
      if (safe && WrittenLately(installed))
        Add(n, false, game + " was being installed in the last hour, maybe from this: scan again later", id, id);
      else if (safe && !internal) Add(n, false, why + " Kept on this drive on purpose?", id, id);
      else if (safe && loader) Add(n, false, why + " A game loader may run it from this folder: check it is not used.", id, id);
      else Add(n, safe && !pi.title.empty(), why, id, id);
    };
    if (kind == 'd') {
      std::string label = pi.content.size() > 20 ? pi.content.substr(20) : "";
      if (label.empty() || !AddonListed(id, label)) return;
      add(true, "This add-on of " + game + " is installed. This is its installer.",
          "/addcont/" + id + "/" + label + "/ac.pkg");
      return;
    }
    if (!TitleListed(id)) return;
    if (kind == 'p') {
      std::string have = InstalledUpdateVersion(id);
      int c = VersionCmp(have, pi.version);
      std::string patch = "/patch/" + id + "/patch.pkg";
      if (c == 0) add(true, "Update" + ver + " of " + game + " is installed. This is its installer.", patch);
      else if (c == 1) add(true, "A newer update of " + game + " (v" + have + ") is installed than this" + ver + ".", patch);
      else if (c == -2 && UpdateListed(id))
        Add(n, false, "An update of " + game + " is installed: check it is this version", id, id);
      return;
    }
    if (RunsFromBackup(id)) {
      Add(n, false, game + " runs from a backup, not from an install of this package: check it is not needed", id, id);
      return;
    }
    // Both by their length: an installed app.pkg reports fewer blocks than it holds.
    uint64_t app = InstalledAppSize(id);
    if (app >= len / 2 && app / 2 <= len) {
      add(true, game + ver + " is installed. This is its installer.", "/app/" + id + "/app.pkg");
      return;
    }
    Add(n, false, game + " is installed, but runs from elsewhere: check it does not need this file", id, id);
  }

  // A game started from a folder or image elsewhere: its app folder holds a link file.
  bool RunsFromBackup(const std::string& id) {
    for (const std::string& b : bases_)
      for (const char* f : {"/mount.lnk", "/mount_img.lnk"}) {
        struct stat st;
        if (lstat((b + "/app/" + id + f).c_str(), &st) == 0) return true;
      }
    return false;
  }

  std::string InstalledUpdateVersion(const std::string& id) {
    for (const std::string& b : bases_) {
      std::string p = b + "/patch/" + id + "/patch.pkg";
      struct stat st;
      if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
      PkgInfo pi = ReadPkgInfo(p, (uint64_t)st.st_size);
      if (!pi.version.empty()) return pi.version;
    }
    return "";
  }

  Node* Find(Node* root, const std::string& path) {
    const std::string& rp = root->name;
    std::string rest;
    if (path == rp) return root;
    if (rp == "/") rest = path.substr(1);
    else if (path.compare(0, rp.size(), rp) == 0 && path.size() > rp.size() && path[rp.size()] == '/')
      rest = path.substr(rp.size() + 1);
    else return nullptr;
    Node* cur = root;
    size_t pos = 0;
    while (cur && pos < rest.size()) {
      size_t s = rest.find('/', pos);
      if (s == std::string::npos) s = rest.size();
      std::string part = rest.substr(pos, s - pos);
      Node* next = nullptr;
      for (Node* c : cur->children)
        if (c->name == part) next = c;
      cur = next;
      pos = s + 1;
    }
    return cur;
  }

  const std::vector<GameTotal>& games_;
  const PlaydenLibrary& playden_;
  const std::set<std::string>& installed_;
  CleanupInputs& inputs_;
  int64_t now_;
  std::vector<std::string> bases_;
  std::set<std::string> kraken_;
  std::set<std::string> runs_from_;  // folders games run from, as UserPath()
  // title ID -> games directly in a homebrew folder, with their paths
  std::map<std::string, std::vector<std::pair<Node*, std::string>>> homebrew_;
  std::vector<CleanItem> out_;
};

}  // namespace

std::string PkgHeaderTitle(const std::string& h) {
  if (h.size() < 0x40 + 36 || h.compare(0, 4, "\x7F" "CNT") != 0) return "";
  // EP0700-PPSA24913_00-ACECOMBAT8000000
  std::string id = h.substr(0x40 + 7, 9);
  return EmbeddedGameId(id) == id ? id : "";
}

// The text of each "key":"value" in `s` from `at`, before `end`.
std::string JsonText(const std::string& s, const char* key, size_t at, size_t end) {
  std::string k = std::string("\"") + key + "\":\"";
  size_t p = s.find(k, at);
  if (p == std::string::npos || p >= end) return "";
  p += k.size();
  std::string v;
  for (; p < end && s[p] != '"'; p++) {
    if (s[p] == '\\' && p + 1 < end) p++;  // paths and ids have no escapes worth decoding
    v += s[p];
  }
  return v;
}

PlaydenLibrary ParsePlaydenLibrary(const std::string& text) {
  PlaydenLibrary lib;
  // Without the spaces and line breaks between tokens, so "key": "value"
  // reads as "key":"value" however the file is laid out.
  std::string s;
  s.reserve(text.size());
  bool in_str = false;
  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (in_str) {
      s += c;
      if (c == '\\' && i + 1 < text.size()) s += text[++i];
      else if (c == '"') in_str = false;
    } else if (c == '"') {
      s += c;
      in_str = true;
    } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
      s += c;
    }
  }
  size_t list = s.find("\"installs\":[");
  if (list == std::string::npos) return lib;
  lib.read = true;
  // Each install's fields, in WriteRecord's order: install_id first.
  const std::string key = "\"install_id\":\"";
  for (size_t at = s.find(key, list); at != std::string::npos;) {
    size_t next = s.find(key, at + key.size());
    size_t end = next == std::string::npos ? s.size() : next;
    std::string id = JsonText(s, "install_id", at, end);
    std::string title = JsonText(s, "title_id", at, end);
    std::string path = JsonText(s, "install_path", at, end);
    std::string state = JsonText(s, "state", at, end);
    if (!id.empty()) lib.known.insert(id);
    // Playden's install states (src/runtime/game_install.h): staging is in use while it prepares,
    // registers or removes the install.
    if (!id.empty() && (state == "preparing" || state == "registering" || state == "removing")) lib.busy.insert(id);
    if (state == "ready") {
      if (!title.empty()) lib.titles.insert(title);
      if (!path.empty()) lib.paths.insert(path);
    }
    at = next;
  }
  return lib;
}

PlaydenLibrary ReadPlaydenLibrary() {
  std::string file = PlaydenListFile();
  if (file.empty()) return {};
  std::string text;
  int fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return {};
  char buf[4096];
  ssize_t n;
  while (text.size() < (8u << 20) && (n = read(fd, buf, sizeof buf)) > 0) text.append(buf, (size_t)n);
  close(fd);
  PlaydenLibrary lib = ParsePlaydenLibrary(text);
#if defined(__PROSPERO__)
  // Playden writes /data paths; the scan sees /user/data.
  std::set<std::string> paths;
  for (const std::string& p : lib.paths) paths.insert(p.compare(0, 6, "/data/") == 0 ? "/user" + p : p);
  lib.paths = paths;
#endif
  return lib;
}

std::string CleanItem::Reason() const {
  size_t at = named.empty() ? std::string::npos : reason.find(kGameNameMark);
  return at == std::string::npos ? reason : reason.substr(0, at) + GameName(named) + reason.substr(at + 1);
}

std::vector<CleanItem> FindCleanup(Node* root, const std::vector<GameTotal>& games, const PlaydenLibrary& playden,
                                   CleanupInputs* inputs) {
  if (!root) return {};
  CleanupInputs unused;
  Finder f(games, playden, inputs ? inputs : &unused);
  f.Walk(root, root->name);
  f.Duplicates(root);
  f.HomebrewTwice();
  return f.Take();
}

const std::vector<CleanItem>& CleanupCache::Items(Node* root, const std::vector<GameTotal>& games,
                                                  const std::string& tree_key, bool* renewed) {
  *renewed = false;
  int64_t now = time(nullptr), settled = INT64_MAX;
  // Taken before the walk: a change during it shows the next time.
  std::string outside = OutsideState(games, now, &settled);
  // made_: the clock may have been set back.
  bool same = valid_ && tree_key == tree_key_ && now >= made_ && now < inputs_.until && outside == outside_;
  if (same)
    for (const auto& f : inputs_.files) {
      int64_t unused = INT64_MAX;
      if (StatText(f.first, now, &unused) == f.second) continue;
      same = false;
      break;
    }
  if (same) return items_;
  inputs_ = CleanupInputs();
  inputs_.until = settled;
  items_ = FindCleanup(root, games, ReadPlaydenLibrary(), &inputs_);
  tree_key_ = tree_key;
  outside_ = std::move(outside);
  made_ = now;
  valid_ = true;
  *renewed = true;
  Log("clean up: worked out, %zu items", items_.size());
  return items_;
}
