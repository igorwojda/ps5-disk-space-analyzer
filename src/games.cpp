// SPDX-License-Identifier: GPL-3.0-or-later
#include "games.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "game_names.h"
#include "scan_io.h"
#include "system.h"
#include "game_dump/game_dump.h"
#include "game_dump/param.h"
#include "platform.h"
#include "uninstall.h"

namespace {

std::mutex g_mu;

struct CachedGame {
  GameInfo info;
  std::set<std::string> folders;  // LookupGame() folders already read
};
std::map<std::string, CachedGame> g_cache;

// Dumps (a .pkg or disk image) with a game's cover, by title ID, found by
// the game scan. Their covers are read from them when shown, never copied.
std::map<std::string, std::string> g_dump_icons;

std::string ReadSmallFile(const std::string& path, size_t limit = 256 * 1024) {
  std::string s;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return s;
  char buf[8192];
  size_t n;
  while (s.size() < limit && (n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  std::fclose(f);
  return s;
}

bool IsFile(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// The title is the game's own (param.json / param.sfo), not from AppGameNames().
bool HasOwnTitle(const GameInfo& info) { return !info.title.empty() && !info.online; }

// Fills in what `info` still lacks from a param.json / param.sfo / icon0.png
// in `dir`. A name read here replaces one from AppGameNames().
void ReadMetadata(const std::string& dir, GameInfo& info) {
  if (!HasOwnTitle(info)) {
    std::string json = ReadSmallFile(dir + "/param.json");
    std::string title = TitleFromParamJson(json);
    if (!title.empty()) {
      info.title = title;
      info.online = false;
      info.kind = AppKindFromParamJson(json);
      info.platform = "PS5";
    } else {
      title = TitleFromParamSfo(ReadSmallFile(dir + "/param.sfo"));
      if (!title.empty()) {
        info.title = title;
        info.online = false;
        info.platform = "PS4";
      }
    }
  }
  if (info.icon.empty() && IsFile(dir + "/icon0.png")) info.icon = dir + "/icon0.png";
}

}  // namespace

bool IsTitleId(const std::string& n) {
  if (n.size() != 9) return false;
  for (int i = 0; i < 4; i++)
    if (n[i] < 'A' || n[i] > 'Z') return false;
  for (int i = 4; i < 9; i++)
    if (n[i] < '0' || n[i] > '9') return false;
  return true;
}

GameInfo LookupGame(const std::string& id, const std::string& folder) {
  std::lock_guard<std::mutex> lock(g_mu);
  auto it = g_cache.find(id);
  const bool fresh = it == g_cache.end();
  if (fresh) {
    it = g_cache.emplace(id, CachedGame{}).first;
    GameInfo& info = it->second.info;
    // System copy first (every installed title), then the home screen's copy
    // (has the icon; external/ for extended storage), then homebrew.
    const std::string dirs[] = {
        "/system_data/priv/appmeta/" + id,
        "/user/appmeta/" + id,
        "/user/appmeta/external/" + id,
        "/system_data/priv/appmeta/external/" + id,
        "/user/app/" + id + "/sce_sys",
        "/data/homebrew/" + id + "/sce_sys",
    };
    for (const std::string& d : dirs) {
      ReadMetadata(d, info);
      if (HasOwnTitle(info) && !info.icon.empty()) break;
    }
  }
  CachedGame& c = it->second;
  GameInfo& info = c.info;
  const bool had_own_title = !fresh && HasOwnTitle(info);
  // The folder being shown (homebrew on USB drives, an extracted dump), the
  // last place searched. Each folder is read once, also when the title was
  // looked up first without one.
  if (!folder.empty() && (!HasOwnTitle(info) || info.icon.empty()) && c.folders.insert(folder).second)
    ReadMetadata(folder + "/sce_sys", info);
  // A dump's cover (LearnFromDump).
  auto dump = g_dump_icons.find(id);
  if (info.icon.empty() && dump != g_dump_icons.end()) info.icon = dump->second;
  if (info.kind.empty()) info.kind = "game";
  // Kept, so its saves and updates are named after it is uninstalled;
  // without metadata, the name it had or the one found online (may come in later).
  if (HasOwnTitle(info)) {
    if (!had_own_title) AppGameNames().Remember(id, info.title);
  } else if (info.title.empty()) {
    info.title = AppGameNames().Name(id);
    info.online = !info.title.empty();
  }
  // No metadata: the title ID's prefix still tells the console it was made for.
  if (info.platform.empty() && id.compare(0, 4, "PPSA") == 0) info.platform = "PS5";
  if (info.platform.empty() && id.compare(0, 4, "CUSA") == 0) info.platform = "PS4";
  return info;
}

void ClearGameCache() {
  std::lock_guard<std::mutex> lock(g_mu);
  g_cache.clear();
  g_dump_icons.clear();
}

void LearnFromDump(const std::string& id, const std::string& path, const GameDump& dump) {
  // Named after another game than it holds: trust neither.
  if (!dump.title_id().empty() && dump.title_id() != id) return;
  if (!dump.title().empty()) AppGameNames().Remember(id, dump.title());
  std::lock_guard<std::mutex> lock(g_mu);
  if (dump.has_icon()) g_dump_icons.emplace(id, path);  // the first one found
  // Looked up before the dump was read: look it up again.
  g_cache.erase(id);
}

bool ReadGameIcon(const std::string& icon, std::string* png) {
  if (icon.empty()) return false;
  if (IsDumpName(icon)) {
    std::unique_ptr<GameDump> dump = OpenGameDump(icon);
    return dump && dump->ReadIcon(png);
  }
  std::string s = ReadSmallFile(icon, 32 << 20);
  if (s.empty()) return false;
  *png = std::move(s);
  return true;
}

// ---------------------------------------------------------------- game data

namespace {

// How deep below a volume root a title ID folder can sit:
// /user/av_contents/photo/NPXS40087/<ID> is the deepest known.
const int kMaxDepth = 5;

std::vector<std::string> Segments(const std::string& path) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= path.size()) {
    size_t s = path.find('/', pos);
    if (s == std::string::npos) s = path.size();
    if (s > pos) out.push_back(path.substr(pos, s - pos));
    pos = s + 1;
  }
  return out;
}

// System apps (NPXS40087 holds every capture) and trophy sets are not games.
bool IsGamePrefix(const std::string& s, size_t i) {
  return s.compare(i, 4, "NPXS") != 0 && s.compare(i, 4, "NPWR") != 0;
}
bool IsGameId(const std::string& name) { return IsTitleId(name) && IsGamePrefix(name, 0); }

bool IsUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlnum(char c) { return IsUpper(c) || IsDigit(c) || (c >= 'a' && c <= 'z'); }

}  // namespace

std::string EmbeddedGameId(const std::string& n) {
  for (size_t i = 0; i + 9 <= n.size(); i++) {
    if (i > 0 && IsAlnum(n[i - 1])) continue;
    if (i + 9 < n.size() && IsAlnum(n[i + 9])) continue;
    std::string id = n.substr(i, 9);
    if (IsGameId(id)) return id;
  }
  return "";
}

std::string GameIdOf(const std::string& name, bool dir) {
  return dir && IsTitleId(name) ? name : EmbeddedGameId(name);
}

namespace {

// The kind of data a system folder holds, whatever the entry inside is named,
// or "" outside those folders.
std::string AreaCategory(const std::vector<std::string>& seg) {
  for (size_t i = 0; i + 1 < seg.size(); i++) {
    if (seg[i] == "av_contents") return "Captures";
    // savedata_prospero_for_cloud/sync/<ID>.dat marks a cloud save. Any case,
    // as IsSavePath() sees it: a USB copy is in PS4/SAVEDATA/<user>/<ID>.
    if (IsSaveName(seg[i])) return "Saves";
    if (seg[i] == "appmeta") return "Metadata";
    if (seg[i] == "license") return "License";  // /user/home/<user>/license/EP9000-PPSA15508_00.rif
    if (seg[i] == "playgo") return "Install data";  // /user/playgo/app/EP9000-CUSA00207_00-...
  }
  return "";
}

}  // namespace

std::string EmbeddedIdCategory(const std::string& path) {
  std::string area = AreaCategory(Segments(path));
  return area.empty() ? "Game dump" : area;
}

std::string UserPath(std::string p) {
  if (p.compare(0, 5, "/data") == 0 && (p.size() == 5 || p[5] == '/')) p = "/user" + p;
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  return p;
}

namespace {

// A link file's text: one path, maybe ending in a newline.
std::string ReadLinkFile(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return "";
  char buf[1024];
  size_t n = std::fread(buf, 1, sizeof(buf), f);
  std::fclose(f);
  std::string s(buf, n);
  s.resize(std::strlen(s.c_str()));
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
  return s;
}

}  // namespace

std::vector<std::string> GameSources(const std::string& id) {
  std::vector<std::string> out;
  std::vector<std::string> bases = Console().title_bases;
  if (bases.empty()) bases.push_back("/user");
  for (const std::string& b : bases)
    for (const char* f : {"/mount_img.lnk", "/mount.lnk"}) {
      std::string p = ReadLinkFile(b + "/app/" + id + f);
      if (!p.empty() && p[0] == '/') out.push_back(UserPath(p));
    }
  return out;
}

bool IsAppTitle(const std::string& id) {
  std::string kind = LookupGame(id, "").kind;
  return !kind.empty() && kind != "game";
}

std::string GameRunsFrom(const std::string& path) {
  size_t s = path.find_last_of('/');
  std::string id = EmbeddedGameId(s == std::string::npos ? path : path.substr(s + 1));
  if (id.empty()) return "";
  std::string want = UserPath(path);
  for (const std::string& src : GameSources(id))
    if (src == want) return id;
  return "";
}

std::string DumpCategory(const std::string& id, const std::string& path, bool dir) {
  std::string want = UserPath(path);
  for (const std::string& src : GameSources(id))
    if (src == want) return "Game image";
  if (!dir && path.size() > 4) {
    std::string ext = path.substr(path.size() - 4);
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext == ".pkg") return "Installer";
  }
  return "Game dump";
}

std::string GameCategory(const std::string& path) {
  std::vector<std::string> seg = Segments(path);
  if (seg.size() < 2) return "Other";
  const std::string& parent = seg[seg.size() - 2];
  std::string area = AreaCategory(seg);
  if (!area.empty()) return area;
  // Playden's PS5 title for a game: what starts it, not its files.
  const std::string& name = seg.back();
  if ((parent == "app" || parent == "homebrew") && name.size() == 9 && name.compare(0, 6, "FAKE78") == 0)
    return "PS5 title";
  if (parent == "app") return "Game";
  if (parent == "patch") return "Update";
  if (parent == "addcont") return "Add-ons";
  if (parent == "homebrew") return "Game dump";
  if (parent == "download") return "Downloads";
  return "Other";
}

GameScanner::~GameScanner() {
  Cancel();
  if (started_) pthread_join(thread_, nullptr);
}

void GameScanner::Start(const std::vector<GameRoot>& roots, const std::vector<std::string>& skip,
                        const std::map<std::string, GameFolder>& named) {
  roots_ = roots;
  skip_ = skip;
  named_ = named;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
  started_ = pthread_create(&thread_, &attr, ThreadMain, this) == 0;
  pthread_attr_destroy(&attr);
  if (!started_) ThreadMain(this);
}

std::vector<GameTotal> GameScanner::Take() { return std::move(result_); }

void* GameScanner::ThreadMain(void* p) {
  std::shared_lock walk(ScanIO());
  LogThread("games");
  auto* self = static_cast<GameScanner*>(p);
  for (const GameRoot& r : self->roots_) {
    if (self->cancel_) break;
    struct stat st;
    if (lstat(r.path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
      Log("games: counting %s", r.path.c_str());
      self->Find(r.path, r, 0, (uint64_t)st.st_dev);
    }
  }
  std::map<std::string, GameTotal> by_id;
  for (auto& f : self->found_) {
    GameTotal& g = by_id[f.first];
    g.id = f.first;
    g.size += f.second.size;
    g.files += f.second.files;
    g.parts.push_back(std::move(f.second));
  }
  self->found_.clear();
  for (auto& kv : by_id) {
    GameTotal& g = kv.second;
    // Leftover home screen data of a game that is gone is not worth a row.
    bool only_meta = std::all_of(g.parts.begin(), g.parts.end(),
                                 [](const GamePart& p) { return p.category == "Metadata"; });
    if (only_meta) continue;
    std::sort(g.parts.begin(), g.parts.end(),
              [](const GamePart& a, const GamePart& b) { return a.size > b.size; });
    self->result_.push_back(std::move(g));
  }
  std::sort(self->result_.begin(), self->result_.end(), [](const GameTotal& a, const GameTotal& b) {
    return a.size != b.size ? a.size > b.size : a.id < b.id;
  });
  self->done_ = true;
  return nullptr;
}

void GameScanner::Find(const std::string& dir, const GameRoot& root, int depth, uint64_t dev) {
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  std::vector<std::string> subdirs;
  while (!cancel_) {
    errno = 0;
    struct dirent* e = readdir(d);
    if (!e) {
      if (errno) {
        if (++read_errors_ <= 20) Log("games: cannot read directory %s: %s", dir.c_str(), strerror(errno));
      }
      break;
    }
    const char* nm = e->d_name;
    if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
    if (e->d_type == DT_DIR || e->d_type == DT_UNKNOWN || e->d_type == DT_REG) subdirs.push_back(nm);
  }
  closedir(d);
  for (const std::string& nm : subdirs) {
    if (cancel_) return;
    std::string path = dir.back() == '/' ? dir + nm : dir + "/" + nm;
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || (uint64_t)st.st_dev != dev) continue;
    bool dir = S_ISDIR(st.st_mode);
    if (!dir && !S_ISREG(st.st_mode)) continue;
    if (std::find(skip_.begin(), skip_.end(), path) != skip_.end()) continue;
    // A folder named after the game, or a dump (folder, package or disk
    // image) with the title ID in its name. A package or image names its
    // game inside too.
    auto known = dir ? named_.find(path) : named_.end();
    std::string id = known != named_.end() ? known->second.id : dir && IsGameId(nm) ? nm : EmbeddedGameId(nm);
    if ((++seen_ & 63) == 0 && LogDue(&logged_, 2000)) Log("games: at %s", path.c_str());
    // A dump's own format is parsed: name the file first, in case it goes wrong.
    if (!dir && IsDumpName(nm)) Log("games: reading dump %s (%llu bytes)", path.c_str(), (unsigned long long)st.st_size);
    std::unique_ptr<GameDump> dump = dir || !IsDumpName(nm) ? nullptr : OpenGameDump(path);
    if (id.empty() && dump && IsGameId(dump->title_id())) id = dump->title_id();
    if (!id.empty()) {
      GamePart part;
      part.category = known != named_.end() ? known->second.category
                      : id == nm ? GameCategory(path)
                      : EmbeddedIdCategory(path);
      if (part.category == "Game dump") part.category = DumpCategory(id, path, dir);
      part.path = path;
      part.volume = root.volume;
      part.size = NewBytes(st, id);
      part.mtime = (int64_t)st.st_mtime;
      part.dir = dir;
      if (dir) Measure(path, dev, id, &part);
      else part.files = 1;
      if (dump) LearnFromDump(id, path, *dump);
      found_.emplace_back(id, std::move(part));
    } else if (dir && depth + 1 < kMaxDepth) {
      Find(path, root, depth + 1, dev);
    }
  }
}

// The bytes an entry of game `id` adds to it: 0 for another name (hard link) of
// a file already counted, as the Folders tab counts it (Scanner::Walk).
uint64_t GameScanner::NewBytes(const struct stat& st, const std::string& id) {
  if (S_ISREG(st.st_mode) && st.st_nlink > 1 &&
      !links_[id].insert({(uint64_t)st.st_dev, (uint64_t)st.st_ino}).second)
    return 0;
  return DiskBytes(st);
}

void GameScanner::Measure(const std::string& path, uint64_t dev, const std::string& id, GamePart* part) {
  DIR* d = opendir(path.c_str());
  if (!d) {
    part->error = true;
    return;
  }
  while (!cancel_) {
    errno = 0;
    struct dirent* e = readdir(d);
    if (!e) {
      if (errno) {
        part->error = true;
        if (++read_errors_ <= 20) Log("games: cannot read directory %s: %s", path.c_str(), strerror(errno));
      }
      break;
    }
    const char* nm = e->d_name;
    if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
    std::string child = path + "/" + nm;
    struct stat st;
    if (lstat(child.c_str(), &st) != 0) {
      part->error = true;
      continue;
    }
    if ((++seen_ & 63) == 0 && LogDue(&logged_, 2000)) Log("games: at %s", child.c_str());
    part->size += NewBytes(st, id);
    part->mtime = std::max(part->mtime, (int64_t)st.st_mtime);
    if (S_ISDIR(st.st_mode)) {
      if ((uint64_t)st.st_dev == dev) Measure(child, dev, id, part);
    } else {
      part->files++;
    }
  }
  closedir(d);
}
