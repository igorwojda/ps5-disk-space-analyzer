// SPDX-License-Identifier: GPL-3.0-or-later
#include "api.h"

#include <dirent.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <map>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "app_identity.h"
#include "browser_layout.h"
#include "build_info.h"
#include "cleanup.h"
#include "game_names.h"
#include "games.h"
#include "platform.h"
#include "report.h"
#include "password.h"
#include "settings.h"
#include "system.h"
#include "tree.h"
#include "uninstall.h"
#include "update/update.h"
#include "web_assets.h"

namespace {

// ---------------------------------------------------------------- state

enum class Phase { Idle, Scanning, Ready, Deleting, Moving };

struct State {
  std::mutex mu;
  Phase phase = Phase::Idle;
  Storage storage;       // the drive g.root holds
  Storage scan_storage;  // the drive being scanned: becomes storage only when the scan finishes
  std::unique_ptr<Scanner> scanner;
  Node* root = nullptr;
  Index index;
  std::vector<Node*> biggest;
  std::unique_ptr<Deleter> deleter;
  uint64_t delete_bytes = 0;
  std::unique_ptr<Mover> mover;
  std::string move_dest;
  uint64_t move_bytes = 0;
  // Last finished delete or move, shown once by the UI.
  int result_seq = 0;
  std::string result_op = "delete";
  uint64_t result_freed = 0, result_errors = 0, result_removed = 0, result_total = 0;
  std::vector<std::string> result_notes;  // what went wrong, in words
  uint64_t result_saves_kept = 0;         // save folders a delete left in place
  bool result_cancelled = false;          // a move stopped by /api/move/cancel
  std::string error;  // last scan error
  time_t scanned = 0;  // when the scan finished
  // Which scan of this run the node ids belong to (see ScanTokenLocked).
  int scan_seq = 0;
  // Games tab: every game's folders on every volume, counted on their own thread.
  std::unique_ptr<GameScanner> game_scanner;
  std::vector<GameTotal> games;
  bool games_ready = false;
  int games_seq = 0;  // each time the games are counted
  // Clean Up's reason for each path it lists, shown in every tab (CleanNoteOf):
  // worked out again once the tree, the games or the saves setting change.
  std::map<std::string, CleanItem> clean_notes;  // node null: only the reason is used
  std::string clean_notes_key;  // what they were worked out for, "" when not yet
  CleanupCache cleanup;         // what Clean Up lists, while it holds
  // Playden's games and their PS5 titles, read when the games are counted.
  PlaydenTitles playden;
  // Report export: scans the chosen drives one by one, then builds the page.
  struct ReportJob {
    bool started_count = false;  // Cancel only a count started for this report.
    std::vector<Storage> scope;       // the drives, in report order
    std::vector<std::string> drives;  // each drive's part once scanned
    std::vector<size_t> todo;         // drives still to scan
    size_t current = 0;               // the drive being scanned
    std::unique_ptr<Scanner> scanner;
    std::string title;                // "All drives", "Internal storage"
    std::string lang = "en";          // the language the page is shown in
    std::string html, name;           // the page and its file name, when done
    // A drive scanned, written once its games' names are in (looked up
    // online), or after kReportNamesWait at most.
    Node* named = nullptr;
    Storage named_storage;
    time_t named_scanned = 0;
    std::vector<size_t> from_root;    // drives of the app's own scan, written the same way
    time_t names_until = 0;
    ~ReportJob() { delete named; }
  };
  std::unique_ptr<ReportJob> report;
};

State g;
std::string g_web_dir;
std::vector<std::string> g_extra;  // extra folders offered as storages
unsigned short g_port = 0;

// Remote Management: other devices on the network may use the app. Off by
// default; saved as "remote" in settings.json, so it stays as set after a restart.
std::atomic<bool> g_remote{false};

void SetRemote(bool on) {
  g_remote = on;
  SetSetting("remote", on);
}

// The settings a page may save through /api/settings, and the JSON each value
// is kept as. fullscreenAsked: the app's own note, not shown in Settings.
// Remote Management has its own route: only the PS5 may change it.
bool SettingValue(const std::string& key, const std::string& v, std::string& json) {
  if (key == "fullscreen" || key == "fullscreenAsked" || key == "deleteSaves") {
    json = v;
    return v == "true" || v == "false";
  }
  if (key == "textSize") {
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    if (v.empty() || *end || !(d >= 0.5 && d <= 1.5)) return false;
    char b[16];
    std::snprintf(b, sizeof b, "%g", d);
    json = b;
    return true;
  }
  if (key == "sort") {  // list order, from the Options menu; Settings does not show it
    json = "\"" + v + "\"";
    return v == "size" || v == "size-asc" || v == "name" || v == "name-desc" || v == "date" || v == "date-desc";
  }
  if (key == "chart") {  // beside the lists: the map (treemap) or the rings, from the menu bar; Settings does not show it
    json = "\"" + v + "\"";
    return v == "map" || v == "rings";
  }
  if (key == "theme") {
    json = "\"" + v + "\"";
    return v == "blue" || v == "black" || v == "contrast";
  }
  if (key == "lang") {  // auto: the language of the console, or of the device showing the page
    static const char* const kLangs[] = {"auto", "en", "ar", "bn", "de", "es", "fa", "fr", "hi", "hu", "id", "it",
                                         "ja", "ko", "pl", "pt-BR", "ru", "th", "tr", "vi", "zh-CN", "zh-TW"};
    json = "\"" + v + "\"";
    for (const char* l : kLangs)
      if (v == l) return true;
    return false;
  }
  return false;
}

#if defined(__PROSPERO__)
extern "C" int sceSystemServiceParamGetInt(int param_id, int* value);
#endif

// The console's system language as a language tag ("pl", "pt-BR"), or "" when
// it cannot be read (on a computer, the page asks the browser instead).
// SCE_SYSTEM_SERVICE_PARAM_ID_LANG (1) gives SceSystemParamLang.
std::string SystemLang() {
#if defined(__PROSPERO__)
  static const char* const kTags[] = {
      "ja", "en-US", "fr", "es", "de", "it", "nl", "pt-PT", "ru", "ko", "zh-TW", "zh-CN", "fi", "sv", "da", "no",
      "pl", "pt-BR", "en-GB", "tr", "es-419", "ar", "fr-CA", "cs", "hu", "el", "ro", "th", "vi", "id", "uk"};
  int v = -1;
  if (sceSystemServiceParamGetInt(1, &v) == 0 && v >= 0 && v < (int)(sizeof kTags / sizeof kTags[0]))
    return kTags[v];
#endif
  return "";
}

// ---------------------------------------------------------------- json

std::string Esc(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 2);
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  return o;
}

std::string Str(const std::string& s) { return "\"" + Esc(s) + "\""; }
std::string Num(uint64_t v) { return std::to_string(v); }
std::string NotesJson(const std::vector<ReleaseNote>& notes) {
  std::string o = "[";
  for (size_t i = 0; i < notes.size(); i++)
    o += (i ? ",{\"version\":" : "{\"version\":") + Str(notes[i].version) + ",\"body\":" + Str(notes[i].body) + "}";
  return o + "]";
}
const char* Bool(bool b) { return b ? "true" : "false"; }

std::string StorageJson(const Storage& s) {
  return "{\"name\":" + Str(s.name) + ",\"path\":" + Str(s.path) + ",\"kind\":" + Str(s.kind) +
         ",\"total\":" + Num(s.total) + ",\"free\":" + Num(s.free) + "}";
}

std::string JoinPath(const std::string& base, const std::string& name) {
  return base.empty() || base.back() == '/' ? base + name : base + "/" + name;
}

// A folder named after a title ID: the game's name, and whether it has an icon.
// True when it wrote the game's name.
bool GameFields(std::ostringstream& o, Node* n, const std::string& path) {
  if (n->isDir && !IsTitleId(n->name)) {
    // A Playden game's files or bottle, named by its store ID ("2610").
    PlaydenFolder pf = PlaydenFolderOf(path, g.playden);
    GameInfo gi = pf.title.empty() ? GameInfo{} : LookupGame(pf.title, "");
    if (!gi.title.empty()) {
      o << ",\"title\":" << Str(gi.title);
      return true;
    }
  }
  // Named by the title ID, or a dump, package or license with it in its name
  // ("PPSA24913-app0.pkg", "EP9000-PPSA15508_00.rif").
  std::string id = GameIdOf(n->name, n->isDir);
  if (id.empty()) return false;
  GameInfo gi = LookupGame(id, n->isDir ? path : "");
  if (gi.title.empty()) return false;
  o << ",\"title\":" << Str(gi.title);
  if (id != n->name) o << ",\"gid\":" << Str(id);
  if (!gi.icon.empty()) o << ",\"icon\":true";
  return true;
}

// The game a path sits inside of: the nearest folder above it named by (or
// after) a title ID, as /user/patch/PPSA01325/patch.pkg. Its title ID in
// `id`; a title "" when none.
GameInfo ParentGame(const std::string& path, std::string* id) {
  for (size_t end = path.rfind('/'); end != std::string::npos && end > 0;) {
    size_t start = path.rfind('/', end - 1);
    size_t from = start == std::string::npos ? 0 : start + 1;
    std::string seg = path.substr(from, end - from);
    *id = GameIdOf(seg, true);
    if (!id->empty()) return LookupGame(*id, path.substr(0, end));
    if (start == std::string::npos) break;
    end = start;
  }
  return GameInfo{};
}

// The title deleting `path` uninstalls, so the UI can tell which other
// warnings that uninstall makes moot.
void UninstallField(std::ostringstream& o, const std::string& path) {
  std::string id = PlanDelete(path, g.playden).uninstall;
  if (!id.empty()) o << ",\"uninstall\":" << Str(id);
  std::string with = RemovedWithTitle(path);
  if (!with.empty()) o << ",\"removedWith\":" << Str(with);
}

// The system partition is only looked at: what is safe there is not known
// well enough for a list of protected folders to cover it, so nothing in its
// scan is deleted, moved or moved into.
bool ReadOnlyScanLocked() { return g.storage.kind == "system"; }

// What Clean Up's notes are worked out for: the tree (a scan, a delete or a
// move), the games counted, and whether saves may be deleted.
std::string CleanNotesKey() {
  return std::to_string(g.scan_seq) + ":" + std::to_string(g.result_seq) + ":" + std::to_string(g.games_seq) + ":" +
         (SavesDeletable() ? "1" : "0");
}

void KeepCleanNotes(const std::vector<CleanItem>& items) {
  g.clean_notes.clear();
  for (const CleanItem& c : items) {
    Node* n = c.node;
    CleanItem& note = g.clean_notes[JoinPath(n->parent ? n->parent->path() : "", n->name)];
    note = c;
    note.node = nullptr;
  }
  g.clean_notes_key = CleanNotesKey();
}

// What Clean Up lists on the scanned drive, worked out again only when what it
// is based on changed. Kept for the other tabs too once the games are counted.
const std::vector<CleanItem>& CleanItems() {
  bool renewed = false;
  const std::vector<CleanItem>& items = g.cleanup.Items(g.root, g.games, CleanNotesKey(), &renewed);
  if (!g.game_scanner && g.games_ready && (renewed || g.clean_notes_key != CleanNotesKey())) KeepCleanNotes(items);
  return items;
}

// Clean Up's reason for `path` ("Log file", "... is installed. This is its
// installer."), so every tab says what Clean Up says about it; null when Clean
// Up does not list it, or before the games are counted (it needs them).
const CleanItem* CleanNoteOf(const std::string& path) {
  if (g.clean_notes_key != CleanNotesKey()) {
    if (!g.root || ReadOnlyScanLocked() || g.game_scanner || !g.games_ready) return nullptr;
    CleanItems();
  }
  auto it = g.clean_notes.find(path);
  return it == g.clean_notes.end() ? nullptr : &it->second;
}

void NoteFields(std::ostringstream& o, const std::string& path) {
  if (const CleanItem* cn = CleanNoteOf(path))
    o << ",\"note\":" << Str(cn->Reason()) << ",\"noteSafe\":" << Bool(cn->safe);
}

// Fields shared by list rows and biggest files. True when it wrote the
// item's own game name ("title"); "ptitle" is the game it sits inside of.
bool ItemFields(std::ostringstream& o, Node* n, const std::string& path) {
  o << "\"id\":" << n->id << ",\"name\":" << Str(n->name) << ",\"path\":" << Str(path)
    << ",\"size\":" << n->size << ",\"files\":" << n->files << ",\"mtime\":" << n->mtime
    << ",\"dir\":" << Bool(n->isDir)
    << ",\"mount\":" << Bool(n->isMount) << ",\"error\":" << Bool(n->error)
    << ",\"protected\":" << Bool(ReadOnlyScanLocked() || n->isMount || IsProtected(path));
  // Saves are locked by the deleteSaves setting, which the page knows too.
  if (IsSavePath(path)) o << ",\"save\":true";
  std::string w = DeleteWarning(path);
  if (!w.empty()) o << ",\"warn\":" << Str(w);
  NoteFields(o, path);
  UninstallField(o, path);
  if (GameFields(o, n, path)) return true;
  std::string pid;
  GameInfo parent = ParentGame(path, &pid);
  if (!parent.title.empty()) o << ",\"ptitle\":" << Str(parent.title) << ",\"pgid\":" << Str(pid);
  if (!parent.title.empty() && !parent.icon.empty()) o << ",\"picon\":true";
  return false;
}

// Chart rings: only what is big enough to see, a few levels deep.
void Rings(std::ostringstream& o, Node* n, int depth, uint64_t min_size) {
  o << "[";
  int count = 0;
  for (Node* c : n->children) {
    if (c->size < min_size || count >= 150) break;  // sorted: the rest are smaller
    if (count++) o << ",";
    o << "{\"id\":" << c->id << ",\"name\":" << Str(c->name) << ",\"size\":" << c->size
      << ",\"dir\":" << Bool(c->isDir);
    std::string gid = GameIdOf(c->name, c->isDir);
    if (!gid.empty()) {
      GameInfo gi = LookupGame(gid, c->isDir ? c->path() : "");
      if (!gi.title.empty()) o << ",\"title\":" << Str(gi.title);
    }
    if (depth > 1 && c->isDir && !c->isMount && !c->children.empty()) {
      o << ",\"kids\":";
      Rings(o, c, depth - 1, min_size);
    }
    o << "}";
  }
  o << "]";
}

// Names as people sort them: case ignored (ASCII), numbers by value ("file 9"
// before "file 10"). The page sorts a folder it holds whole by the rules of
// the language shown; this is the order across the pages of a bigger one.
int CompareNames(const std::string& a, const std::string& b) {
  auto digit = [](char c) { return c >= '0' && c <= '9'; };
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (digit(a[i]) && digit(b[j])) {
      while (i < a.size() && a[i] == '0') i++;
      while (j < b.size() && b[j] == '0') j++;
      size_t ie = i, je = j;
      while (ie < a.size() && digit(a[ie])) ie++;
      while (je < b.size() && digit(b[je])) je++;
      if (ie - i != je - j) return ie - i < je - j ? -1 : 1;
      if (int c = a.compare(i, ie - i, b, j, je - j)) return c;
      i = ie, j = je;
      continue;
    }
    int ca = std::tolower((unsigned char)a[i++]), cb = std::tolower((unsigned char)b[j++]);
    if (ca != cb) return ca - cb;
  }
  if (i < a.size() || j < b.size()) return i < a.size() ? 1 : -1;
  return a.compare(b);
}

// A folder's children in a list order of the page (web/app.js SORTS, whose
// rules sortItems() has too); any other `sort` is biggest first.
std::vector<Node*> SortedChildren(const Node* n, const std::string& sort) {
  std::vector<Node*> v = n->children;
  auto by_name = [](const Node* a, const Node* b) {
    int c = CompareNames(a->name, b->name);
    return c ? c : a->id < b->id ? -1 : a->id > b->id;
  };
  auto by_size = [&](const Node* a, const Node* b) {
    return a->size != b->size ? (a->size > b->size ? -1 : 1) : by_name(a, b);
  };
  const bool desc = sort == "name-desc" || sort == "date-desc";
  if (sort == "name" || sort == "name-desc") {
    std::sort(v.begin(), v.end(), [&](Node* a, Node* b) { return (desc ? by_name(b, a) : by_name(a, b)) < 0; });
  } else if (sort == "date" || sort == "date-desc") {
    std::sort(v.begin(), v.end(), [&](Node* a, Node* b) {
      if (!a->mtime != !b->mtime) return a->mtime != 0;  // undated last
      if (a->mtime != b->mtime) return desc ? a->mtime > b->mtime : a->mtime < b->mtime;
      return by_size(a, b) < 0;
    });
  } else if (sort == "size-asc") {
    std::sort(v.begin(), v.end(), [&](Node* a, Node* b) {
      return a->size != b->size ? a->size < b->size : by_name(a, b) < 0;
    });
  } else {
    std::sort(v.begin(), v.end(), [&](Node* a, Node* b) { return by_size(a, b) < 0; });
  }
  return v;
}

// The most children one /api/node reply lists: a bigger folder comes in pages.
constexpr size_t kNodePage = 5000;

// A folder with one page of its children, sorted by the query's `sort`: the
// page with the child of id `focus`, else the one named `name`, else the one
// at row `at` of the whole folder (the last page when it has fewer rows).
std::string NodeJson(Node* n, const std::map<std::string, std::string>& query) {
  auto param = [&](const char* key) {
    auto it = query.find(key);
    return it == query.end() ? std::string() : it->second;
  };
  std::vector<Node*> kids = SortedChildren(n, param("sort"));
  const std::string focus = param("focus"), name = param("name");
  auto found = kids.end();
  if (!focus.empty()) {
    uint32_t id = (uint32_t)std::strtoul(focus.c_str(), nullptr, 10);
    found = std::find_if(kids.begin(), kids.end(), [&](Node* c) { return c->id == id; });
  }
  if (found == kids.end() && !name.empty())
    found = std::find_if(kids.begin(), kids.end(), [&](Node* c) { return c->name == name; });
  size_t row = found != kids.end() ? (size_t)(found - kids.begin()) : (size_t)std::strtoull(param("at").c_str(), nullptr, 10);
  if (row >= kids.size()) row = kids.empty() ? 0 : kids.size() - 1;
  const size_t offset = row / kNodePage * kNodePage;
  const size_t end = std::min(kids.size(), offset + kNodePage);
  std::ostringstream o;
  std::string path = n->path();
  o << "{";
  ItemFields(o, n, path);
  o << ",\"parent\":" << (n->parent ? (long long)n->parent->id : -1LL);
  // Breadcrumb from the scan root.
  std::vector<Node*> chain;
  for (Node* a = n; a; a = a->parent) chain.push_back(a);
  std::reverse(chain.begin(), chain.end());
  o << ",\"crumbs\":[";
  for (size_t i = 0; i < chain.size(); i++) {
    o << (i ? "," : "") << "{\"id\":" << chain[i]->id << ",\"name\":" << Str(chain[i]->name);
    std::string gid = i ? GameIdOf(chain[i]->name, chain[i]->isDir) : "";
    if (!gid.empty()) {
      GameInfo gi = LookupGame(gid, chain[i]->isDir ? chain[i]->path() : "");
      if (!gi.title.empty()) o << ",\"title\":" << Str(gi.title);
    }
    o << "}";
  }
  o << "]";
  o << ",\"children\":[";
  for (size_t i = offset; i < end; i++) {
    Node* c = kids[i];
    o << (i > offset ? "," : "") << "{";
    ItemFields(o, c, JoinPath(path, c->name));
    o << "}";
  }
  // Where the page is in the folder, and how many children come after it.
  o << "],\"offset\":" << offset << ",\"total\":" << kids.size() << ",\"page\":" << kNodePage
    << ",\"more\":" << (kids.size() - end);
  // Rings: about half a degree is the smallest visible segment.
  o << ",\"rings\":";
  Rings(o, n, 4, std::max<uint64_t>(1, n->size / 720));
  o << "}";
  return o.str();
}

Node* FindNode(Node* root, const std::string& path);

// A file's type, as web/app.js fileKind() names it, for the types Biggest
// Files can show on their own: "pkg", "disk", "video", or "" for the rest.
std::string FileTypeOf(const std::string& name) {
  std::string n;
  for (char c : name) n += (char)std::tolower((unsigned char)c);
  if (n.compare(0, 8, "download") == 0 && n.size() >= 12 && n.compare(n.size() - 4, 4, ".dat") == 0 &&
      std::all_of(n.begin() + 8, n.end() - 4, [](char c) { return c >= '0' && c <= '9'; }))
    return "pkg";  // a game being downloaded
  // A copy or rotated log: go by the name before.
  for (const char* tail : {".backup", ".bak", ".old", ".before-hide"}) {
    size_t len = std::strlen(tail);
    if (n.size() > len && n.compare(n.size() - len, len, tail) == 0) { n.resize(n.size() - len); break; }
  }
  size_t dot = n.rfind('.');
  if (dot != std::string::npos && dot + 1 < n.size() &&
      std::all_of(n.begin() + dot + 1, n.end(), [](char c) { return c >= '0' && c <= '9'; })) {
    n.resize(dot);
    dot = n.rfind('.');
  }
  if (dot == std::string::npos || dot == 0) return "";
  std::string ext = " " + n.substr(dot + 1) + " ";
  if (ext == " pkg ") return "pkg";
  // .ffpkg is a disk image (UFS, for ShadowMountPlus), not a package.
  if (std::string(" exfat ffpkg ffpfs ffpfsc iso img ").find(ext) != std::string::npos) return "disk";
  if (std::string(" mp4 mkv webm mov avi m4v ").find(ext) != std::string::npos) return "video";
  return "";
}

// The biggest files of one type: "pkg", "disk", "video", "save", or "name":
// the files whose name holds `query`, ignoring case (".log", "backup"). Saves are
// what IsSavePath() says, the same files Protect Game Saves keeps, so the list
// agrees with what can be deleted; not files named like save data elsewhere
// (every PS4 game has a param.sfo). Any other type: all of them.
std::vector<Node*> BiggestOfType(const std::string& type, const std::string& query) {
  if (type == "name") {
    std::string q;
    for (char c : query) q += (char)std::tolower((unsigned char)c);
    if (q.empty()) return g.biggest;
    return BiggestFiles(g.root, 500, [&q](const Node* f, bool) {
      std::string n;
      for (char c : f->name) n += (char)std::tolower((unsigned char)c);
      return n.find(q) != std::string::npos;
    });
  }
  if (type == "save") {
    Node* bottles = Console().playden_bottles.empty() ? nullptr : FindNode(g.root, Console().playden_bottles);
    return BiggestFiles(
        g.root, 500, [](const Node*, bool in_save) { return in_save; },
        [bottles](const Node* d) { return d == bottles || (d->parent ? IsSaveName(d->name) : IsSavePath(d->name)); });
  }
  if (type == "pkg" || type == "disk" || type == "video")
    return BiggestFiles(g.root, 500, [&type](const Node* f, bool) { return FileTypeOf(f->name) == type; });
  return g.biggest;
}

std::string BiggestJson(const std::vector<Node*>& biggest) {
  std::ostringstream o;
  o << "[";
  for (size_t i = 0; i < biggest.size(); i++) {
    Node* n = biggest[i];
    std::string parent = n->parent ? n->parent->path() : "";
    o << (i ? "," : "") << "{";
    ItemFields(o, n, JoinPath(parent, n->name));
    o << ",\"folder\":" << Str(parent) << ",\"parentId\":" << (n->parent ? n->parent->id : g.root->id);
    // Ancestors below the root, so the chart can light up the path.
    std::vector<uint32_t> chain;
    for (Node* a = n; a && a != g.root; a = a->parent) chain.push_back(a->id);
    std::reverse(chain.begin(), chain.end());
    o << ",\"chain\":[";
    for (size_t k = 0; k < chain.size(); k++) o << (k ? "," : "") << chain[k];
    o << "]}";
  }
  o << "]";
  return o.str();
}

// Clean Up tab: likely leftovers on the scanned drive, safe ones first. The
// games are counted first: a PS4 copy of a PS5 game is found from them.
std::string CleanupJson() {
  std::ostringstream o;
  o << "{\"state\":\"" << (g.scanner || g.game_scanner || !g.games_ready ? "counting" : "ready") << "\",\"items\":[";
  // A copy: the saves setting changes without the lock, and the notes looked up
  // below would then work the list out again.
  std::vector<CleanItem> items;
  if (g.root && !ReadOnlyScanLocked()) items = CleanItems();
  for (size_t i = 0; i < items.size(); i++) {
    const CleanItem& c = items[i];
    Node* n = c.node;
    std::string parent = n->parent ? n->parent->path() : "";
    o << (i ? "," : "") << "{";
    bool named = ItemFields(o, n, JoinPath(parent, n->name));
    o << ",\"folder\":" << Str(parent) << ",\"parentId\":" << (n->parent ? n->parent->id : g.root->id)
      << ",\"safe\":" << Bool(c.safe) << ",\"reason\":" << Str(c.Reason());
    // A file or a folder not named by title ID: the game it is for, with its icon.
    if (!named && !c.title.empty() && (!n->isDir || !IsTitleId(n->name))) {
      GameInfo gi = LookupGame(c.title, "");
      o << ",\"gid\":" << Str(c.title);
      if (!gi.title.empty()) o << ",\"title\":" << Str(gi.title);
      if (!gi.icon.empty()) o << ",\"icon\":true";
    }
    std::vector<uint32_t> chain;
    for (Node* a = n; a && a != g.root; a = a->parent) chain.push_back(a->id);
    std::reverse(chain.begin(), chain.end());
    o << ",\"chain\":[";
    for (size_t k = 0; k < chain.size(); k++) o << (k ? "," : "") << chain[k];
    o << "]}";
  }
  // Names still looked up online: the page asks again.
  o << "],\"namesPending\":" << Bool(AppGameNames().Pending()) << "}";
  return o.str();
}

// The node for `path` in the scanned tree, or null when it is not in it.
Node* FindNode(Node* root, const std::string& path) {
  if (!root) return nullptr;
  const std::string& rp = root->name;
  std::string rest;
  if (path == rp) return root;
  if (rp == "/") rest = path.substr(1);
  else if (path.compare(0, rp.size(), rp) == 0 && path.size() > rp.size() && path[rp.size()] == '/')
    rest = path.substr(rp.size() + 1);
  else return nullptr;
  Node* n = root;
  size_t pos = 0;
  while (n && pos < rest.size()) {
    size_t s = rest.find('/', pos);
    if (s == std::string::npos) s = rest.size();
    std::string name = rest.substr(pos, s - pos);
    Node* next = nullptr;
    for (Node* c : n->children)
      if (c->name == name) next = c;
    n = next;
    pos = s + 1;
  }
  return n;
}

// True when `path` is strictly inside the folder `dir`.
bool IsInside(const std::string& path, const std::string& dir) {
  if (dir == "/") return path.size() > 1 && path[0] == '/';
  return path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/';
}

const GamePart* FindGamePart(const std::string& path) {
  for (const GameTotal& gt : g.games)
    for (const GamePart& part : gt.parts)
      if (part.path == path) return &part;
  return nullptr;
}

// FindNode for many paths at once: each folder's children are put in a map by
// name the first time a path goes through it, instead of searched one by one
// for every path (a selection of a whole big folder).
class NodeFinder {
 public:
  explicit NodeFinder(Node* root) : root_(root) {}
  Node* Find(const std::string& path) {
    if (!root_) return nullptr;
    const std::string& rp = root_->name;
    if (path == rp) return root_;
    size_t pos;
    if (rp == "/") pos = 1;
    else if (path.size() > rp.size() && path.compare(0, rp.size(), rp) == 0 && path[rp.size()] == '/') pos = rp.size() + 1;
    else return nullptr;
    Node* n = root_;
    while (n && pos < path.size()) {
      size_t s = path.find('/', pos);
      if (s == std::string::npos) s = path.size();
      auto& kids = kids_[n];
      if (kids.empty())
        for (Node* c : n->children) kids.emplace(c->name, c);
      auto it = kids.find(path.substr(pos, s - pos));
      n = it == kids.end() ? nullptr : it->second;
      pos = s + 1;
    }
    return n;
  }

 private:
  Node* root_;
  std::unordered_map<const Node*, std::unordered_map<std::string, Node*>> kids_;
};

// A cut item to paste, given by path: it may come from an earlier scan of
// another storage. Only an existing, unprotected entry inside a listed storage
// (from `storages`, ListStorages) other than the system partition, never a
// volume mounted there.
bool CutSourceOk(const std::string& path, const std::vector<Storage>& storages, NodeFinder& finder) {
  // Checked by text below, so only one spelling of a path: no //, . or ..
  if (path == "/" || !IsCanonicalPath(path)) return false;
  if (IsLocked(path)) return false;
  bool listed = false;
  for (const Storage& st : storages)
    if (st.kind != "system" && IsInside(path, st.path)) listed = true;
  if (!listed && !ReadOnlyScanLocked() && finder.Find(path)) listed = true;
  if (!listed) return false;
  size_t slash = path.find_last_of('/');
  std::string parent = slash == 0 ? "/" : path.substr(0, slash);
  struct stat st, pst;
  return lstat(path.c_str(), &st) == 0 && stat(parent.c_str(), &pst) == 0 && st.st_dev == pst.st_dev;
}

// What a delete or move request selected: nodes of the scanned tree by id
// (ids=1,2,3) and game folders on any volume by path (paths=a\nb). A move also
// takes cut items by path (srcs=a\nb, with their sizes from the scan they were
// cut in as sizes=1,2). Protected items are dropped, and so is anything inside
// another selected folder.
std::vector<PathTarget> SelectedLocked(const Request& req, bool cut = false) {
  // Every pick with its node in the scanned tree and its size: the node's,
  // else the game folder's, else the size the cut item had when it was cut.
  std::vector<PathTarget> picks;
  NodeFinder finder(g.root);
  auto it = req.query.find("ids");
  std::string ids = it == req.query.end() ? "" : it->second;
  size_t pos = 0;
  while (pos < ids.size() && !ReadOnlyScanLocked()) {
    size_t c = ids.find(',', pos);
    if (c == std::string::npos) c = ids.size();
    Node* n = g.index.Get((uint32_t)std::strtoul(ids.substr(pos, c - pos).c_str(), nullptr, 10));
    pos = c + 1;
    if (!n || !n->parent || n->isMount) continue;  // never the root
    std::string path = n->path();
    if (!IsLocked(path)) picks.push_back({path, n, n->size});
  }
  it = req.query.find("paths");
  std::string plist = it == req.query.end() ? "" : it->second;
  std::unordered_map<std::string, const GamePart*> parts;  // game folders by path
  if (!plist.empty() || cut)
    for (const GameTotal& gt : g.games)
      for (const GamePart& part : gt.parts) parts.emplace(part.path, &part);
  if (!plist.empty()) {
    pos = 0;
    while (pos < plist.size()) {
      size_t c = plist.find('\n', pos);
      if (c == std::string::npos) c = plist.size();
      std::string path = plist.substr(pos, c - pos);
      pos = c + 1;
      // Only folders the game count found, never an arbitrary path.
      auto part = parts.find(path);
      if (part == parts.end() || IsLocked(path)) continue;
      Node* n = finder.Find(path);
      picks.push_back({path, n, n ? n->size : part->second->size});
    }
  }
  if (cut) {
    std::vector<Storage> storages = ListStorages(g_extra);
    it = req.query.find("srcs");
    std::string slist = it == req.query.end() ? "" : it->second;
    it = req.query.find("sizes");
    std::string sizes = it == req.query.end() ? "" : it->second;
    size_t spos = 0;
    pos = 0;
    while (pos < slist.size()) {
      size_t c = slist.find('\n', pos);
      if (c == std::string::npos) c = slist.size();
      std::string path = slist.substr(pos, c - pos);
      pos = c + 1;
      size_t sc = sizes.find(',', spos);
      if (sc == std::string::npos) sc = sizes.size();
      uint64_t size = spos < sizes.size() ? std::strtoull(sizes.substr(spos, sc - spos).c_str(), nullptr, 10) : 0;
      spos = sc + 1;
      if (!CutSourceOk(path, storages, finder)) continue;
      Node* n = finder.Find(path);
      auto part = n ? parts.end() : parts.find(path);
      picks.push_back({path, n, n ? n->size : part != parts.end() ? part->second->size : size});
    }
  }
  // Each path once, and nothing inside another selected folder: look its
  // parent folders up instead of comparing it with every other pick.
  std::unordered_set<std::string> chosen;
  for (const PathTarget& t : picks) chosen.insert(t.path);
  auto inside_chosen = [&](const std::string& path) {
    for (size_t s = path.find_last_of('/'); s != std::string::npos && s > 0; s = path.find_last_of('/', s - 1))
      if (chosen.count(path.substr(0, s))) return true;
    return path.size() > 1 && path[0] == '/' && chosen.count("/");
  };
  std::vector<PathTarget> top;
  std::unordered_set<std::string> seen;
  for (PathTarget& t : picks)
    if (seen.insert(t.path).second && !inside_chosen(t.path)) top.push_back(std::move(t));
  return top;
}

// Names the scan the node ids belong to, across restarts too: the scan count
// and the ids both start over with each run, so either alone would let an old
// selection name another file. Opaque to clients, safe in a URL as it is.
std::string ScanTokenLocked() {
  static const std::string launch = [] {
    std::string id = AppLaunchId();
    if (IsUuidV8(id)) return id;
    // No launch ID could be made ("unknown" in every such run): the start time.
    struct timespec ts = {};
    clock_gettime(CLOCK_REALTIME, &ts);
    return "t" + std::to_string((long long)ts.tv_sec) + "." + std::to_string(ts.tv_nsec) + "." +
           std::to_string((long long)getpid());
  }();
  return launch + "-" + std::to_string(g.scan_seq);
}

// True when a request names nodes by id but not as the current scan's
// (scan from /api/status): the drive was scanned again, or the app
// restarted, since they were selected.
bool StaleIdsLocked(const Request& req) {
  auto it = req.query.find("ids");
  if (it == req.query.end() || it->second.empty()) return false;
  auto s = req.query.find("scan");
  return s == req.query.end() || s->second != ScanTokenLocked();
}

void StaleError(Response& res) {
  res.status = 409;
  res.type = "application/json";
  res.body = "{\"error\":\"The drive was scanned again since these items were selected. Select them again.\","
             "\"stale\":true}";
}

// A folder items may be moved into: a storage on the list (not the system
// partition), or an unprotected folder of the scanned tree.
bool MoveDestinationOk(const std::string& dest) {
  for (const Storage& st : ListStorages(g_extra))
    if (st.path == dest) return st.kind != "system";
  if (ReadOnlyScanLocked()) return false;
  Node* n = FindNode(g.root, dest);
  return n && n->isDir && !n->isMount && !IsLocked(dest);
}

std::string GamesJson() {
  std::ostringstream o;
  o << "{\"state\":\"" << (g.scanner || g.game_scanner ? "counting" : g.games_ready ? "ready" : "idle") << "\",\"games\":[";
  for (size_t i = 0; i < g.games.size(); i++) {
    const GameTotal& gt = g.games[i];
    GameInfo gi = LookupGame(gt.id, gt.parts.empty() ? "" : gt.parts[0].path);
    o << (i ? "," : "") << "{\"id\":" << Str(gt.id) << ",\"size\":" << gt.size << ",\"files\":" << gt.files;
    if (!gi.title.empty()) o << ",\"title\":" << Str(gi.title);
    if (!gi.icon.empty()) o << ",\"icon\":true";
    o << ",\"kind\":" << Str(gi.kind);
    if (!gi.platform.empty()) o << ",\"platform\":" << Str(gi.platform);
    o << ",\"parts\":[";
    for (size_t k = 0; k < gt.parts.size(); k++) {
      const GamePart& part = gt.parts[k];
      Node* n = FindNode(g.root, part.path);
      o << (k ? "," : "") << "{\"cat\":" << Str(part.category) << ",\"path\":" << Str(part.path)
        << ",\"volume\":" << Str(part.volume) << ",\"size\":" << part.size << ",\"files\":" << part.files
        << ",\"mtime\":" << part.mtime
        << ",\"error\":" << Bool(part.error) << ",\"protected\":" << Bool(IsProtected(part.path));
      if (!part.dir) o << ",\"dir\":false";
      if (IsSavePath(part.path)) o << ",\"save\":true";
      // In the scanned tree: the Folders tab can show it.
      if (n && n->parent) o << ",\"node\":" << n->id << ",\"parent\":" << n->parent->id;
      std::string w = DeleteWarning(part.path);
      if (!w.empty()) o << ",\"warn\":" << Str(w);
      NoteFields(o, part.path);
      UninstallField(o, part.path);
      o << "}";
    }
    o << "]}";
  }
  o << "],\"namesPending\":" << Bool(AppGameNames().Pending()) << "}";
  return o.str();
}

// Fills in what the uninstall of a plan's title frees, as far as the scan and
// the game count know.
void SetSystemSizes(DeletePlan& plan) {
  for (const std::string& p : plan.system_removes) {
    uint64_t bytes = 0;
    if (Node* n = FindNode(g.root, p)) bytes = n->size;
    else if (const GamePart* part = FindGamePart(p)) bytes = part->size;
    plan.system_sizes.push_back(bytes);
    plan.system_bytes += bytes;
  }
}

// Whether a folder holds game saves somewhere inside: from the scanned tree
// when it is in it, else from the disk (an item cut in an earlier scan).
bool NodeHasSaves(const Node* n, const std::string& path) {
  for (const Node* c : n->children) {
    if (!c->isDir) continue;
    std::string cp = path + "/" + c->name;
    if (IsSavePath(cp) || NodeHasSaves(c, cp)) return true;
  }
  return false;
}
bool DiskHasSaves(const std::string& path, uint64_t dev) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || (uint64_t)st.st_dev != dev) return false;
  DIR* d = opendir(path.c_str());
  if (!d) return true;  // could not be checked: taken to hold some
  std::vector<std::string> names;
  while (struct dirent* e = readdir(d)) {
    const char* nm = e->d_name;
    if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
    names.push_back(nm);
  }
  closedir(d);
  for (const std::string& nm : names) {
    std::string cp = path + "/" + nm;
    if (IsSavePath(cp) || DiskHasSaves(cp, dev)) return true;
  }
  return false;
}
bool HasSavesInside(const PathTarget& t) {
  if (t.node) return NodeHasSaves(t.node, t.path);
  struct stat st;
  return lstat(t.path.c_str(), &st) == 0 && DiskHasSaves(t.path, (uint64_t)st.st_dev);
}

// ---------------------------------------------------------------- transitions (locked)

// A scan, move or delete can walk the same folders as the count.
void StopCountLocked() {
  if (!g.game_scanner) return;
  g.game_scanner.reset();  // cancels and joins
  g.games_ready = false;
}

// Count every game's data again, on all volumes (not just the scanned one).
void StartGamesLocked() {
  g.game_scanner.reset();  // cancels and waits for a running one
  std::vector<GameRoot> roots;
  for (const Storage& st : ListStorages(g_extra)) {
#if defined(__PROSPERO__)
    if (st.kind == "system") continue;
#else
    // On a computer only the folders given on the command line (test data).
    if (std::find(g_extra.begin(), g_extra.end(), st.path) == g_extra.end()) continue;
#endif
    roots.push_back({st.path, st.name});
  }
  std::vector<std::string> skip = SkipList();
#if defined(__PROSPERO__)
  // System folders keep their own per-title files (share, licenses).
  for (const char* p : {"/user/system", "/user/license", "/user/settings"}) skip.push_back(p);
#endif
  // Playden's games are folders named by store ID: counted with their PS5 title.
  g.playden = ReadPlaydenTitles(Console().homebrew);
  std::map<std::string, GameFolder> named;
  for (const auto& kv : g.playden) {
    const std::string& install = kv.first;
    std::string folder = install.compare(0, 6, "steam-") == 0 ? install.substr(6) : install;
    for (const std::string& games : Console().playden_games) named[games + "/" + folder] = {kv.second, "Game"};
    if (!Console().playden_bottles.empty()) named[Console().playden_bottles + "/" + install] = {kv.second, "Saves"};
  }
  g.game_scanner = std::make_unique<GameScanner>();
  g.game_scanner->Start(roots, skip, named);
}

void FinishScanLocked() {
  bool cancelled = g.scanner->Cancelled();
  uint64_t items = g.scanner->Items();
  Node* r = g.scanner->TakeRoot();
  g.scanner.reset();
  if (cancelled) {
    delete r;
    g.phase = g.root ? Phase::Ready : Phase::Idle;
    // A cancelled refresh restores the previous tree and any interrupted count.
    if (g.root && !g.games_ready) StartGamesLocked();
    Log("scan cancelled");
    return;
  }
  delete g.root;
  g.index.Clear();
  g.storage = g.scan_storage;
  g.root = r;
  g.index.Add(r);
  g.scan_seq++;
  g.biggest = BiggestFiles(r, 500);
  g.phase = Phase::Ready;
  g.scanned = time(nullptr);
  QuerySpace(g.storage.path, &g.storage.total, &g.storage.free);
  Log("scan done: %llu items, %llu bytes", (unsigned long long)items, (unsigned long long)r->size);
  ClearGameCache();
  StartGamesLocked();
}

// Put `fresh`, a new scan of `n`'s path made after files in it changed, in
// place of n's contents and details, and fix the sizes above it. Takes fresh.
// n and the folders above keep their stamps, so a delete or move of one still
// sees changes made since the drive was scanned. The new scan is
// made by the deleter or mover on its own thread: a big folder takes long, and
// every request waits while the tree is locked.
void ReplaceLocked(Node* n, Node* fresh) {
  if (!fresh) return;
  int64_t dsize = (int64_t)fresh->size - (int64_t)n->size;
  int64_t dfiles = (int64_t)fresh->files - (int64_t)n->files;
  for (Node* c : n->children) {
    g.index.Remove(c);
    delete c;
  }
  n->children = std::move(fresh->children);
  fresh->children.clear();
  for (Node* c : n->children) {
    c->parent = n;
    g.index.Add(c);
  }
  n->size = fresh->size;
  n->files = fresh->files;
  n->link = std::move(fresh->link);
  // Not read at all: its type and time are not known, so the scanned ones stay.
  if (fresh->mtime || !fresh->error) {
    n->isDir = fresh->isDir;
    n->mtime = fresh->mtime;
  }
  n->error = fresh->error;
  if (!fresh->stamp) n->stamp = 0;  // failed the check: refused until the next scan
  delete fresh;
  for (Node* a = n->parent; a; a = a->parent) {
    a->size = (uint64_t)std::max<int64_t>(0, (int64_t)a->size + dsize);
    a->files = (uint64_t)std::max<int64_t>(0, (int64_t)a->files + dfiles);
  }
  ResortUp(n);
}

void FinishDeleteLocked() {
  auto results = g.deleter->Results();
  g.result_freed = g.deleter->Freed();
  g.result_errors = g.deleter->Errors();
  g.result_total = results.size();
  g.result_removed = 0;
  g.result_notes = g.deleter->Notes();
  g.result_saves_kept = g.deleter->SavesKept();
  g.result_cancelled = false;
  std::vector<std::string> touched = g.deleter->Touched();
  g.deleter.reset();
  for (auto& res : results) {
    Node* n = res.node;
    if (!n) {  // on another volume: not in the tree
      if (res.gone) g.result_removed++;
      continue;
    }
    if (res.gone && n->parent) {
      g.index.Remove(n);
      DetachAndFree(n);
      g.result_removed++;
      continue;
    }
    ReplaceLocked(n, res.fresh);  // partly deleted
  }
  // What the uninstalls removed besides the selection (updates, add-ons).
  for (const std::string& p : touched) {
    Node* n = FindNode(g.root, p);
    struct stat st;
    if (n && n->parent && lstat(p.c_str(), &st) != 0 && errno == ENOENT) {
      g.index.Remove(n);
      DetachAndFree(n);
    }
  }
  RecountHardLinks(g.root);
  g.biggest = BiggestFiles(g.root, 500);
  g.result_op = "delete";
  g.result_seq++;
  g.phase = Phase::Ready;
  QuerySpace(g.storage.path, &g.storage.total, &g.storage.free);
  StartGamesLocked();
  Log("delete done: freed %llu bytes, %llu errors", (unsigned long long)g.result_freed,
      (unsigned long long)g.result_errors);
}

// The scanned folder a move puts items in, or null when the scan does not show
// what is inside it (another volume, also one mounted in the scanned tree).
Node* MoveDestNodeLocked(const std::string& path) {
  Node* n = FindNode(g.root, path);
  return n && !n->isMount ? n : nullptr;
}

// Reads a folder's own size again after entries moved in or out: some file
// systems grow and shrink a folder with its entries. Not what is inside it.
void RefreshOwnSizeLocked(Node* dir) {
  struct stat st;
  if (lstat(dir->path().c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return;
  uint64_t size = DiskBytes(st);
  for (const Node* c : dir->children) size += c->size;
  int64_t d = (int64_t)size - (int64_t)dir->size;
  if (!d) return;
  for (Node* a = dir; a; a = a->parent) a->size = (uint64_t)std::max<int64_t>(0, (int64_t)a->size + d);
  ResortUp(dir);
}

void FinishMoveLocked() {
  auto results = g.mover->Results();
  g.result_freed = g.mover->Moved();
  g.result_errors = g.mover->Errors();
  g.result_total = results.size();
  g.result_removed = 0;
  g.result_notes = g.mover->Notes();
  g.result_saves_kept = 0;
  g.result_cancelled = g.mover->Cancelled();
  g.mover.reset();
  // The folder the items went to, when it is part of this scan.
  Node* dest = MoveDestNodeLocked(g.move_dest);
  std::vector<Node*> arrived;
  std::unordered_set<Node*> left;  // folders items moved out of
  for (auto& res : results) {
    Node* n = res.node;
    if (res.gone) g.result_removed++;
    if (res.arrived) {
      g.index.Add(res.arrived);
      arrived.push_back(res.arrived);
    }
    if (!n) continue;  // on another volume: not in the tree
    if (res.gone && n->parent) left.insert(n->parent);
    if (res.renamed && dest) {  // the same files in another folder: keep their nodes and ids
      Detach(n);
      n->stamp = res.stamp;
      arrived.push_back(n);
    } else if (res.gone && n->parent) {
      g.index.Remove(n);
      DetachAndFree(n);
    } else {
      ReplaceLocked(n, res.fresh);  // partly moved
    }
  }
  for (Node* dir : left) RefreshOwnSizeLocked(dir);
  // After every item left its old place, so none is below what is dropped here.
  for (Node* n : arrived) {
    // An entry of that name was gone from the drive since the scan, or the
    // item would not have moved there.
    auto& in = dest->children;
    auto old = std::find_if(in.begin(), in.end(), [&](const Node* c) { return c->name == n->name; });
    if (old != in.end()) {
      Node* stale = *old;
      g.index.Remove(stale);
      DetachAndFree(stale);
    }
    Attach(n, dest);
  }
  if (!arrived.empty()) RefreshOwnSizeLocked(dest);
  RecountHardLinks(g.root);
  g.biggest = BiggestFiles(g.root, 500);
  g.result_op = "move";
  g.result_seq++;
  g.phase = Phase::Ready;
  QuerySpace(g.storage.path, &g.storage.total, &g.storage.free);
  StartGamesLocked();
  Log("move done: %llu of %llu items, %llu bytes, %llu errors", (unsigned long long)g.result_removed,
      (unsigned long long)g.result_total, (unsigned long long)g.result_freed,
      (unsigned long long)g.result_errors);
}

void PollReportLocked();

void PollLocked() {
  if (g.phase == Phase::Scanning && g.scanner && g.scanner->Done()) FinishScanLocked();
  if (g.phase == Phase::Deleting && g.deleter && g.deleter->Done()) FinishDeleteLocked();
  if (g.phase == Phase::Moving && g.mover && g.mover->Done()) FinishMoveLocked();
  if (g.game_scanner && g.game_scanner->Done()) {
    g.games = g.game_scanner->Take();
    g.game_scanner.reset();
    g.games_ready = true;
    g.games_seq++;
    Log("games counted: %zu", g.games.size());
    // Names now: an installed game's is kept, the others are asked online
    // before the Games tab needs them.
    for (const GameTotal& gt : g.games) LookupGame(gt.id, gt.parts.empty() ? "" : gt.parts[0].path);
  }
  PollReportLocked();
}

const char* PhaseName(Phase p) {
  switch (p) {
    case Phase::Idle: return "idle";
    case Phase::Scanning: return "scanning";
    case Phase::Ready: return "ready";
    case Phase::Deleting: return "deleting";
    case Phase::Moving: return "moving";
  }
  return "idle";
}

// ---------------------------------------------------------------- handlers

void Json(Response& res, int status, const std::string& body) {
  res.status = status;
  res.type = "application/json";
  res.body = body;
}

void Error(Response& res, int status, const std::string& msg) {
  Json(res, status, "{\"error\":" + Str(msg) + "}");
}

void Static(const Request& req, Response& res) {
  std::string p = req.path == "/" ? "/index.html" : req.path;
  const Asset* a = FindAsset(p.c_str());
  // Development: a language file added since the build is read from the web folder.
  static const Asset kNewLang = {"", "application/json", nullptr, 0};
  if (!a && !g_web_dir.empty() && p.compare(0, 6, "/i18n/") == 0 && p.find("..") == std::string::npos &&
      p.size() > 11 && p.compare(p.size() - 5, 5, ".json") == 0)
    a = &kNewLang;
  if (!a) {
    Error(res, 404, "not found");
    return;
  }
  res.type = a->type;
  if (res.type.compare(0, 5, "text/") == 0 || res.type == "application/javascript")
    res.type += "; charset=utf-8";
  if (!g_web_dir.empty()) {  // development: edit files without rebuilding
    std::ifstream f(g_web_dir + p, std::ios::binary);
    if (f) {
      std::ostringstream ss;
      ss << f.rdbuf();
      res.body = ss.str();
      return;
    }
    if (a == &kNewLang) {
      Error(res, 404, "not found");
      return;
    }
  }
  res.data = a->data;
  res.size = a->size;
}

// HTML5 application cache: the PS5 browser keeps the page and its files, so
// opening the tile while the payload is not running shows app.js's "not
// running" screen instead of the browser's network error. The comment holds a
// hash of every built-in file: any change to the UI makes the browser fetch it
// again. In development (web folder) there is none, so nothing is cached.
void AppCache(Response& res) {
  if (!g_web_dir.empty()) {
    Error(res, 404, "not found");
    return;
  }
  static const std::string manifest = [] {
    uint64_t h = 1469598103934665603ULL;  // FNV-1a
    for (size_t i = 0; const Asset* a = AssetAt(i); i++)
      for (size_t k = 0; k < a->size; k++) h = (h ^ a->data[k]) * 1099511628211ULL;
    char tag[17];
    std::snprintf(tag, sizeof tag, "%016llx", (unsigned long long)h);
    // Every language's file too: the offline screen shows in the language last used.
    std::string langs;
    for (size_t i = 0; const Asset* a = AssetAt(i); i++)
      if (std::strncmp(a->path, "/i18n/", 6) == 0) langs += std::string(a->path) + "\n";
    return std::string("CACHE MANIFEST\n# ") + AppVersion() + " " + tag +
           "\nCACHE:\n/app.css\n/i18n.js\n/server_text.js\n/app.js\n/update.js\n/dialog.js\n/toast.js\n/support_qr.js\n/icon0.png\n"
           "/fonts/Lato-Regular.ttf\n/fonts/Lato-Bold.ttf\n" + langs + "NETWORK:\n*\n";
  }();
  res.type = "text/cache-manifest";
  res.cache = "no-cache";
  res.body = manifest;
}

// A web file's text: from the web folder in development, else built in.
std::string AssetText(const std::string& p) {
  if (!g_web_dir.empty()) {
    std::ifstream f(g_web_dir + p, std::ios::binary);
    if (f) {
      std::ostringstream ss;
      ss << f.rdbuf();
      return ss.str();
    }
  }
  const Asset* a = FindAsset(p.c_str());
  return a ? std::string((const char*)a->data, a->size) : std::string();
}

bool ReportBusy() { return g.report && g.report->html.empty(); }

// Answers a delete or move asked for while an update installs: the new version
// stops this copy and would leave it half done. g.mu is held here and around
// StartUpdate, so an update and a delete or move can never both start.
bool RefusedForUpdateLocked(Response& res) {
  if (!UpdateInstalling()) return false;
  Error(res, 409, "Wait for the update to finish, then try again");
  return true;
}

// How long a report waits for game names looked up online.
const time_t kReportNamesWait = 30;

bool ReportNamesIn(const State::ReportJob& j) {
  return !AppGameNames().Pending() || time(nullptr) >= j.names_until;
}

// The app's scan is about to be forgotten: a report still waiting to write it
// takes the tree over, as if it had scanned the drive itself.
void KeepRootForReportLocked() {
  auto* j = g.report.get();
  if (!j) return;
  for (size_t i : j->from_root) {  // one at most: a drive is in the scope once
    if (g.storage.path != j->scope[i].path) continue;
    j->current = i;
    j->named = g.root;
    j->named_storage = j->scope[i];
    j->named_scanned = g.scanned;
    g.root = nullptr;
    j->from_root.clear();
    return;
  }
}

// Next step of the report: take a finished drive, start the next one, and
// build the page once every drive is in and the games are counted.
void PollReportLocked() {
  auto* j = g.report.get();
  // Reports need the game totals before serializing each drive. Let the
  // count finish before starting a second walk on the same filesystem.
  if (!j || !j->html.empty() || g.game_scanner) return;
  if (j->scanner && j->scanner->Done()) {
    Node* r = j->scanner->TakeRoot();
    j->scanner.reset();
    Storage st = j->scope[j->current];
    QuerySpace(st.path, &st.total, &st.free);
    if (r) {
      AskReportNames(r);
      j->named = r;
      j->named_storage = st;
      j->named_scanned = time(nullptr);
      j->names_until = time(nullptr) + kReportNamesWait;
    }
  }
  if (j->named && ReportNamesIn(*j)) {
    j->drives[j->current] = ReportDriveJson({j->named, j->named_storage, j->named_scanned, &g.games});
    delete j->named;
    j->named = nullptr;
  }
  if (!j->from_root.empty() && g.phase == Phase::Ready && ReportNamesIn(*j)) {
    for (size_t i : j->from_root) {
      if (g.root && g.storage.path == j->scope[i].path) j->drives[i] = ReportDriveJson({g.root, j->scope[i], g.scanned, &g.games});
      else j->todo.push_back(i);  // scanned again meanwhile
    }
    j->from_root.clear();
  }
  if (j->named || !j->from_root.empty()) return;  // one tree at a time
  if (!j->scanner && !j->todo.empty()) {
    j->current = j->todo.front();
    j->todo.erase(j->todo.begin());
    j->scanner = std::make_unique<Scanner>();
    j->scanner->Start(j->scope[j->current].path, SkipList());
    Log("report scan: %s", j->scope[j->current].path.c_str());
  }
  if (!j->scanner && j->todo.empty() && !g.game_scanner) {
    // The page carries its translations: it is opened on a computer, without the app.
    ReportLang lang;
    lang.code = j->lang;
    if (lang.code != "en") lang.dict = AssetText("/i18n/" + lang.code + ".json");
    lang.scripts = {AssetText("/server_text.js"), AssetText("/i18n.js")};
    j->html = ReportHtml(AssetText("/report.html"), j->title, j->drives, j->scope, g.games, g.games_ready, lang);
    j->name = ReportFileName(j->title, time(nullptr));
    Log("report ready: %zu drives, %zu bytes", j->scope.size(), j->html.size());
  }
}

std::string ReportStatusJson() {
  auto* j = g.report.get();
  if (!j) return "{\"state\":\"idle\"}";
  std::ostringstream o;
  const char* state = !j->html.empty() ? "ready" : j->scanner ? "scanning" : "games";
  o << "{\"state\":\"" << state << "\",\"total\":" << j->scope.size()
    << ",\"index\":" << (j->scope.size() - j->todo.size()) << ",\"drives\":[";
  for (size_t i = 0; i < j->scope.size(); i++) o << (i ? "," : "") << Str(j->scope[i].name);
  o << "]";
  if (j->scanner)
    o << ",\"name\":" << Str(j->scope[j->current].name) << ",\"items\":" << j->scanner->Items()
      << ",\"bytes\":" << j->scanner->Bytes() << ",\"current\":" << Str(j->scanner->CurrentPath());
  if (!j->html.empty()) o << ",\"size\":" << j->html.size() << ",\"file\":" << Str(j->name);
  o << "}";
  return o.str();
}

std::string TargetsJson() {
  std::string o = "[";
  auto list = ReportTargets(g_extra);
  for (size_t i = 0; i < list.size(); i++)
    o += (i ? "," : "") + std::string("{\"name\":") + Str(list[i].name) + ",\"path\":" + Str(list[i].path) +
         ",\"kind\":" + Str(list[i].kind) + "}";
  return o + "]";
}

}  // namespace

void ApiInit(const std::string& web_dir, const std::vector<std::string>& extra, unsigned short port) {
  g_web_dir = web_dir;
  g_extra = extra;
  g_port = port;
#if defined(__PROSPERO__)
  // Older builds marked "off" with an empty file instead.
  if (unlink("/data/disk-space-analyzer/remote-off") == 0) SetSetting("remote", false);
#endif
  g_remote = SettingBool("remote", false);
  SetSavesDeletable(SettingBool("deleteSaves", false));
  Log("game saves %s", SavesDeletable() ? "may be deleted" : "are protected");
  Log("remote management %s", g_remote ? "on" : "off");
  Log("remote management password %s", WebPassword().empty() ? "off" : "set");
}

void ApiHandle(const Request& req, Response& res) {
  const std::string& p = req.path;
  // From the PS5 itself: loopback, or its own LAN address. Unknown counts as remote.
  bool local = !req.peer_ip.empty() && (IsLoopback(req.peer_ip) || req.peer_ip == req.local_ip);
  if (!local && !g_remote) {
    if (p.compare(0, 5, "/api/") == 0) {
      Error(res, 403, "Remote Management is turned off");
    } else {
      res.status = 403;
      res.type = "text/html; charset=utf-8";
      res.body = "<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width\">"
                 "<title>Disk Space Analyzer</title>"
                 "<body style=\"font:20px sans-serif;background:#081d36;color:#dfe7f2;padding:2em\">"
                 "<h1>Remote Management is off</h1>"
                 "<p>Turn it on in Disk Space Analyzer on the PS5: Settings, Remote Management.</p>";
    }
    return;
  }
  if (p == "/app.appcache") {
    AppCache(res);
    return;
  }
  if (p.compare(0, 5, "/api/") != 0) {
    Static(req, res);
    return;
  }

  // Only the app's own page may change anything. Any web page can send a form
  // POST to a LAN address, but not with a header of its own: that needs a CORS
  // preflight this server never allows.
  if (req.method != "GET" && req.method != "HEAD") {
    auto h = req.headers.find("x-dsa");
    if (h == req.headers.end() || h->second != "1") {
      Error(res, 403, "Requests that change anything must come from the app's page");
      return;
    }
  }

  // What the user did, in the log: every request that changes something, with
  // its arguments (never a password), and from where. Reads are polls: left out.
  if (req.method != "GET" && req.method != "HEAD" && p != "/api/ui") {
    std::string args;
    for (auto& kv : req.query) {
      std::string v = kv.first.find("password") != std::string::npos ? "***" : LogSafe(kv.second);
      args += " " + LogSafe(kv.first, 40) + "=" + v;
    }
    Log("request %s %s%s (%s)", req.method.c_str(), LogSafe(p).c_str(), args.c_str(),
        local ? "PS5" : req.peer_ip.c_str());
  }

  // Log Out: this device forgets its cookie, and has to type the password again.
  if (p == "/api/logout" && req.method == "POST") {
    res.headers += SignOutCookie();
    Json(res, 200, "{}");
    return;
  }

  // A password set on the PS5: another device types it once (/api/login),
  // then its cookie lets it in. The page's own files need none: they hold no data.
  if (!local && !WebPassword().empty()) {
    if (p == "/api/login" && req.method == "POST") {
      auto it = req.query.find("password");
      if (it == req.query.end() || !CheckWebPassword(it->second)) {
        Error(res, 403, "Wrong password");
        return;
      }
      res.headers += SignInCookie();
      Json(res, 200, "{}");
      return;
    }
    if (!SignedIn(req)) {
      Error(res, 401, "Password required");
      return;
    }
    if (p == "/api/info") res.headers += SignInCookie();  // the page opened: another 400 days
  }
  if (p == "/api/login") {  // no password, or the PS5 itself: nothing to type
    Json(res, 200, "{}");
    return;
  }

  // POST password=: sets the Remote Management password, "" turns it off.
  // Only the PS5 may, and only the PS5 is told it (/api/info). It guards
  // Remote Management, so it is set only while that is on.
  if (p == "/api/password" && req.method == "POST") {
    if (!local) {
      Error(res, 403, "The password can only be changed on the PS5");
      return;
    }
    auto it = req.query.find("password");
    if (it != req.query.end() && !it->second.empty() && !g_remote) {
      Error(res, 409, "Turn on Remote Management first");
      return;
    }
    if (it == req.query.end() || !SetWebPassword(it->second)) {
      Error(res, 400, "Not a password");
      return;
    }
    Log("remote management password %s", it->second.empty() ? "off" : "set");
    Json(res, 200, "{\"password\":" + Str(WebPassword()) + "}");
    return;
  }

  if (p == "/api/info") {
    // A request from another device arrived on the LAN address already. The
    // PS5 browser uses 127.0.0.1, so ask the routing table instead.
    std::string ip = IsLoopback(req.local_ip) ? LanAddress() : req.local_ip;
    std::string full = BrowserFullscreenJson();  // "" when not on a PS5
    if (!full.empty()) full = ",\"fullscreen\":" + full;
    // Development builds only: a release has no build time.
    std::string built = *AppBuildTime() ? ",\"built\":" + Str(AppBuildTime()) : std::string();
    Json(res, 200, "{\"version\":" + Str(AppVersion()) + ",\"build\":" + Str(AppBuildId()) + built + ",\"ip\":" + Str(ip) + ",\"port\":" + Num(g_port) +
                      ",\"remote\":" + (g_remote ? "true" : "false") + ",\"systemLang\":" + Str(SystemLang()) + full +
                      ",\"locked\":" + (WebPassword().empty() ? "false" : "true") +
                      (local ? ",\"password\":" + Str(WebPassword()) : std::string()) + "}");
    return;
  }

  // GET: settings.json. POST ?key=&value=: saves one setting, answers with them all.
  if (p == "/api/settings") {
    if (req.method == "POST") {
      auto k = req.query.find("key"), v = req.query.find("value");
      std::string json;
      if (k == req.query.end() || v == req.query.end() || !SettingValue(k->second, v->second, json)) {
        Error(res, 400, "Not a setting, or not one of its values");
        return;
      }
      SetSettingJson(k->second, json);
      if (k->second == "deleteSaves") SetSavesDeletable(json == "true");
    }
    Json(res, 200, SettingsJson());
    return;
  }

  if (p == "/api/remote" && req.method == "POST") {
    // Only the console may change who else gets in.
    if (!local) {
      Error(res, 403, "Remote Management can only be changed on the PS5");
      return;
    }
    auto it = req.query.find("on");
    SetRemote(it != req.query.end() && it->second == "1");
    Log("remote management %s", g_remote ? "on" : "off");
    Json(res, 200, std::string("{\"remote\":") + (g_remote ? "true" : "false") + "}");
    return;
  }

  if (p == "/api/browser-layout" && req.method == "POST") {
    auto q = [&](const char* k) {
      auto it = req.query.find(k);
      return it != req.query.end() && it->second == "1";
    };
    bool started = StartBrowserLayout(q("full"), q("auto"), g_port);
    Json(res, 200, std::string("{\"started\":") + (started ? "true" : "false") + "}");
    return;
  }

  if (p == "/api/icon") {
    // Only by title ID, so this never serves an arbitrary file.
    auto it = req.query.find("id");
    std::string id = it == req.query.end() ? "" : it->second;
    std::string icon = IsTitleId(id) ? LookupGame(id, "").icon : "", png;
    if (!ReadGameIcon(icon, &png)) {
      Error(res, 404, "no icon");
      return;
    }
    res.type = "image/png";
    res.cache = "max-age=86400";
    res.body = std::move(png);
    return;
  }

  if (p == "/api/update") {
    // check=1: the app was opened or brought back; check=manual: Check for Updates.
    auto c = req.query.find("check");
    std::string how = c != req.query.end() ? c->second : "";
    UpdateStatus u = GetUpdateStatus(how == "manual" ? UpdateCheck::kManual
                                     : how == "1"    ? UpdateCheck::kAsked
                                                     : UpdateCheck::kAuto);
    Json(res, 200, "{\"state\":" + Str(u.state) + ",\"checking\":" + (u.checking ? "true" : "false") +
                       ",\"unmanaged\":" + (u.unmanaged ? "true" : "false") +
                       ",\"pldmgr\":" + Str(u.pldmgr) + ",\"current\":" + Str(u.current) + ",\"latest\":" +
                       Str(u.latest) + ",\"error\":" + Str(u.error) + ",\"notes\":" + NotesJson(u.notes) + "}");
    return;
  }

  // The page reports each screen it shows: what the user saw before a crash.
  if (p == "/api/ui" && req.method == "POST") {
    auto it = req.query.find("screen");
    std::string screen = it == req.query.end() ? "" : LogSafe(it->second, 40);
    Log("ui: %s (%s)", screen.c_str(), local ? "PS5" : req.peer_ip.c_str());
    Json(res, 200, "{}");
    return;
  }

  // The log, for a bug report: open it in a browser, save, attach.
  if (p == "/api/log") {
    res.status = 200;
    res.type = "text/plain; charset=utf-8";
    // The header names the install and this run, so a log sent in joins the rest from that console.
    std::string head = std::string("Disk Space Analyzer ") + AppVersion() + ", build " + AppBuildId() + ", " +
                       AppIdentityLine() + "\n";
    std::string text = LogText(512 * 1024);
    res.body = head + (text.empty() ? "No log: the app writes one only on the PS5.\n" : text);
    return;
  }

  // Home asks every few seconds to see drives come and go: answer without
  // waiting on the lock (g_extra is set once, before the server starts).
  if (p == "/api/storages") {
    std::string o = "[";
    auto path = req.query.find("path");
    auto list = ListStorages(g_extra, path == req.query.end() ? "" : path->second);
    for (size_t i = 0; i < list.size(); i++) o += (i ? "," : "") + StorageJson(list[i]);
    Json(res, 200, o + "]");
    return;
  }

  std::lock_guard<std::mutex> lock(g.mu);
  // A finished walk is still pending until PollLocked publishes it. Honour a
  // cancellation first so it cannot start another walk or replace the old tree.
  if (p == "/api/cancel" && req.method == "POST" && g.scanner) g.scanner->Cancel();
  PollLocked();

  if (p == "/api/status") {
    std::ostringstream o;
    o << "{\"phase\":\"" << PhaseName(g.phase) << "\"";
    if (g.phase == Phase::Scanning) o << ",\"storage\":" << StorageJson(g.scan_storage);
    else if (g.root) o << ",\"storage\":" << StorageJson(g.storage);
    if (g.root)
      o << ",\"root\":" << g.root->id << ",\"rootSize\":" << g.root->size
        << ",\"scan\":" << Str(ScanTokenLocked());
    if (g.scanner)
      o << ",\"items\":" << g.scanner->Items() << ",\"bytes\":" << g.scanner->Bytes()
        << ",\"current\":" << Str(g.scanner->CurrentPath());
    if (g.deleter)
      o << ",\"index\":" << g.deleter->Index() << ",\"total\":" << g.deleter->Total()
        << ",\"freed\":" << g.deleter->Freed() << ",\"goal\":" << g.delete_bytes
        << ",\"current\":" << Str(g.deleter->CurrentPath());
    if (g.mover)
      o << ",\"index\":" << g.mover->Index() << ",\"total\":" << g.mover->Total()
        << ",\"moved\":" << g.mover->Moved() << ",\"goal\":" << g.move_bytes
        << ",\"dest\":" << Str(g.move_dest) << ",\"current\":" << Str(g.mover->CurrentPath())
        << ",\"cancelling\":" << (g.mover->Cancelling() ? "true" : "false");
    o << ",\"result\":{\"op\":" << Str(g.result_op) << ",\"seq\":" << g.result_seq << ",\"freed\":" << g.result_freed
      << ",\"errors\":" << g.result_errors << ",\"removed\":" << g.result_removed
      << ",\"total\":" << g.result_total << ",\"savesKept\":" << g.result_saves_kept
      << ",\"cancelled\":" << (g.result_cancelled ? "true" : "false") << ",\"notes\":[";
    for (size_t i = 0; i < g.result_notes.size(); i++) o << (i ? "," : "") << Str(g.result_notes[i]);
    o << "]}}";
    Json(res, 200, o.str());
  } else if (p == "/api/scan" && req.method == "POST") {
    if (g.phase == Phase::Scanning || g.phase == Phase::Deleting || g.phase == Phase::Moving || ReportBusy()) {
      Error(res, 409, "busy");
      return;
    }
    auto it = req.query.find("path");
    if (it == req.query.end() || it->second.empty()) {
      Error(res, 400, "missing path");
      return;
    }
    // Only a listed storage can be scanned, never an arbitrary folder.
    Storage s;
    bool found = false;
    for (auto& st : ListStorages(g_extra))
      if (st.path == it->second) s = st, found = true;
    if (!found) {
      Error(res, 400, "not a storage");
      return;
    }
    // Join any previous count before walking the drive.
    StopCountLocked();
    g.scan_storage = s;
    // Before the walk starts, so a crash during it still has this line.
    Log("scan start: %s (%s, %s)", s.path.c_str(), s.kind.c_str(),
        s.name.c_str());
    g.scanner = std::make_unique<Scanner>();
    g.scanner->Start(s.path, SkipList());
    g.phase = Phase::Scanning;
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/cancel" && req.method == "POST") {
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/move/cancel" && req.method == "POST") {
    if (g.mover) {
      g.mover->Cancel();
      Log("move cancelled");
    }
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/forget" && req.method == "POST") {
    // Back on Home: the scan is dropped, so reopening the app stays on Home.
    if (g.phase == Phase::Ready) {
      g.cleanup.Clear();
      KeepRootForReportLocked();
      delete g.root;
      g.root = nullptr;
      g.index.Clear();
      g.biggest.clear();
      g.phase = Phase::Idle;
      Log("scan forgotten");
    }
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/node") {
    if (!g.root) {
      Error(res, 404, "no scan");
      return;
    }
    auto it = req.query.find("id");
    Node* n = it == req.query.end() ? g.root : g.index.Get((uint32_t)std::strtoul(it->second.c_str(), nullptr, 10));
    if (!n) {
      Error(res, 404, "gone");
      return;
    }
    Json(res, 200, NodeJson(n, req.query));
  } else if (p == "/api/biggest") {
    auto it = req.query.find("type"), q = req.query.find("q");
    std::string type = it == req.query.end() ? "" : it->second;
    std::string query = q == req.query.end() ? "" : q->second.substr(0, 200);
    Json(res, 200, g.root ? BiggestJson(BiggestOfType(type, query)) : "[]");
  } else if (p == "/api/games") {
    Json(res, 200, GamesJson());
  } else if (p == "/api/cleanup") {
    Json(res, 200, CleanupJson());
  } else if (p == "/api/delete" && req.method == "POST") {
    if (g.phase != Phase::Ready || ReportBusy()) {
      Error(res, 409, "busy");
      return;
    }
    if (RefusedForUpdateLocked(res)) return;
    if (StaleIdsLocked(req)) {
      StaleError(res);
      return;
    }
    std::vector<PathTarget> top = SelectedLocked(req);
    if (top.empty()) {
      Error(res, 400, "nothing deletable selected");
      return;
    }
    // Games are uninstalled first, so their other folders go with them; then
    // updates and add-ons whose game stays; then plain files.
    std::vector<std::pair<PathTarget, DeletePlan>> planned;
    for (const PathTarget& t : top) {
      DeletePlan plan = PlanDelete(t.path, g.playden);
      if (!plan.refuse.empty()) {
        Error(res, 400, plan.refuse);
        return;
      }
      SetSystemSizes(plan);
      planned.push_back({t, plan});
    }
    auto rank = [](const DeletePlan& p) {
      return !p.uninstall.empty() ? 0 : !p.uninstall_update.empty() || !p.addon_title.empty() ? 1 : 2;
    };
    std::stable_sort(planned.begin(), planned.end(),
                     [&](const auto& a, const auto& b) { return rank(a.second) < rank(b.second); });
    std::vector<DeletePlan> plans;
    top.clear();
    // Each title's uninstall counts once, and what it removes anyway (files in
    // its folders, its update) is not counted again.
    g.delete_bytes = 0;
    std::vector<std::string> uninstalled;
    for (const auto& tp : planned) {
      const std::string& id = tp.second.uninstall;
      if (id.empty() || std::find(uninstalled.begin(), uninstalled.end(), id) != uninstalled.end()) continue;
      uninstalled.push_back(id);
      uint64_t own = 0;
      for (const auto& other : planned)
        if (other.second.uninstall == id && RemovedWithTitle(other.first.path) == id) own += other.first.size;
      g.delete_bytes += std::max(own, tp.second.system_bytes);
    }
    // What a title's uninstall takes along waits for it: when the console
    // refuses, or does not finish, it stays with the title.
    for (auto& tp : planned) {
      if (!tp.second.uninstall.empty()) continue;
      for (const auto& title : planned)
        if (!title.second.uninstall.empty() && GoesWithUninstall(tp.first.path, title.second)) {
          tp.second.depends_on = title.second.uninstall;
          break;
        }
    }
    // An update whose game goes too needs no uninstall of its own: the game's
    // takes it, and what is left is deleted. Each other update counts once.
    std::vector<std::string> updates;
    for (auto& tp : planned) {
      DeletePlan& plan = tp.second;
      const std::string id = plan.uninstall_update;
      if (id.empty()) continue;
      if (std::find(uninstalled.begin(), uninstalled.end(), id) != uninstalled.end()) {
        plan.uninstall_update.clear();
        plan.system_removes.clear();
        plan.system_sizes.clear();
        plan.system_bytes = 0;
        continue;
      }
      if (std::find(updates.begin(), updates.end(), id) != updates.end()) continue;
      updates.push_back(id);
      uint64_t own = 0;
      for (const auto& other : planned)
        if (other.second.uninstall_update == id) own += other.first.size;
      g.delete_bytes += std::max(own, plan.system_bytes);
    }
    // Add-ons the same way, each add-on counted once.
    std::vector<std::string> addons;  // "<title>/<label>"
    for (auto& tp : planned) {
      DeletePlan& plan = tp.second;
      if (plan.addon_title.empty()) continue;
      if (std::find(uninstalled.begin(), uninstalled.end(), plan.addon_title) != uninstalled.end()) {
        plan.addon_title.clear();
        plan.addon_labels.clear();
        plan.system_removes.clear();
        plan.system_sizes.clear();
        plan.system_bytes = 0;
        continue;
      }
      bool fresh = false;
      for (const std::string& label : plan.addon_labels) {
        std::string key = plan.addon_title + "/" + label;
        if (std::find(addons.begin(), addons.end(), key) == addons.end()) addons.push_back(key), fresh = true;
      }
      if (fresh) g.delete_bytes += std::max(tp.first.size, plan.system_bytes);
    }
    for (const auto& tp : planned) {
      top.push_back(tp.first);
      plans.push_back(tp.second);
      std::string with = RemovedWithTitle(tp.first.path);
      bool covered = !tp.second.uninstall_update.empty() || !tp.second.addon_title.empty() ||
                     (!with.empty() && std::find(uninstalled.begin(), uninstalled.end(), with) != uninstalled.end());
      if (!covered) g.delete_bytes += tp.first.size;
      std::string how = !tp.second.uninstall.empty()          ? " (uninstall " + tp.second.uninstall + ")"
                        : !tp.second.uninstall_update.empty() ? " (uninstall update " + tp.second.uninstall_update + ")"
                                                              : "";
      for (const std::string& label : tp.second.addon_labels)
        how += " (uninstall add-on " + tp.second.addon_title + " " + label + ")";
      Log("delete: %s%s", tp.first.path.c_str(), how.c_str());
    }
    StopCountLocked();
    g.deleter = std::make_unique<Deleter>();
    g.deleter->Start(top, plans);
    g.phase = Phase::Deleting;
    Json(res, 200, "{\"ok\":true,\"count\":" + Num(top.size()) + "}");
  } else if (p == "/api/move" && req.method == "POST") {
    if (g.phase != Phase::Ready || ReportBusy()) {
      Error(res, 409, "busy");
      return;
    }
    if (RefusedForUpdateLocked(res)) return;
    if (StaleIdsLocked(req)) {
      StaleError(res);
      return;
    }
    auto it = req.query.find("dest");
    std::string dest = it == req.query.end() ? "" : it->second;
    while (dest.size() > 1 && dest.back() == '/') dest.pop_back();
    if (dest.empty() || !MoveDestinationOk(dest)) {
      Error(res, 400, "Items cannot be moved to this folder");
      return;
    }
    // Leave out what is already there, and never a folder into itself.
    std::vector<PathTarget> top;
    for (const PathTarget& t : SelectedLocked(req, true)) {
      DeletePlan plan = PlanDelete(t.path, g.playden);
      if (!plan.refuse.empty() || !plan.uninstall.empty() || !plan.uninstall_update.empty() ||
          !plan.addon_title.empty() || !plan.playden_forget.empty()) {
        Error(res, 400, "Installed games can't be moved: the console (or Playden) would lose track of them");
        return;
      }
      if (dest == t.path || IsInside(dest, t.path)) {
        Error(res, 400, "A folder cannot be moved into itself");
        return;
      }
      if (!SavesDeletable() && HasSavesInside(t)) {
        Error(res, 400, "Game saves are protected, and this folder holds some. To move it, turn off Protect Game "
                        "Saves in Settings");
        return;
      }
      size_t slash = t.path.find_last_of('/');
      std::string parent = slash == 0 ? "/" : t.path.substr(0, slash);
      if (parent != dest) top.push_back(t);
    }
    if (top.empty()) {
      Error(res, 400, "Nothing to move: the items are already in this folder, or no longer exist");
      return;
    }
    // Moving to another volume copies the data: it has to fit there.
    struct stat dst;
    uint64_t need = 0, total = 0, free = 0;
    if (stat(dest.c_str(), &dst) != 0) {
      Error(res, 400, "Destination folder not found");
      return;
    }
    for (const PathTarget& t : top) {
      struct stat sst;
      if (lstat(t.path.c_str(), &sst) == 0 && sst.st_dev != dst.st_dev) need += t.size;
    }
    if (need && QuerySpace(dest, &total, &free) && need > free) {
      Json(res, 400, "{\"error\":\"not enough space\",\"need\":" + Num(need) + ",\"free\":" + Num(free) + "}");
      return;
    }
    g.move_bytes = 0;
    for (const PathTarget& t : top) {
      g.move_bytes += t.size;
      Log("move: %s -> %s", t.path.c_str(), dest.c_str());
    }
    g.move_dest = dest;
    StopCountLocked();
    g.mover = std::make_unique<Mover>();
    g.mover->Start(top, dest, MoveDestNodeLocked(dest) != nullptr);
    g.phase = Phase::Moving;
    Json(res, 200, "{\"ok\":true,\"count\":" + Num(top.size()) + "}");
  } else if (p == "/api/report/targets") {
    Json(res, 200, TargetsJson());
  } else if (p == "/api/report/start" && req.method == "POST") {
    if (g.phase == Phase::Scanning || g.phase == Phase::Deleting || g.phase == Phase::Moving || ReportBusy()) {
      Error(res, 409, "busy");
      return;
    }
    // All drives (but the system partition), or the listed drives asked for.
    auto list = ListStorages(g_extra);
    auto job = std::make_unique<State::ReportJob>();
    if (req.query.count("all")) {
      for (const Storage& st : list)
        if (st.kind != "system") job->scope.push_back(st);
    } else {
      auto it = req.query.find("paths");
      std::string plist = it == req.query.end() ? "" : it->second;
      size_t pos = 0;
      while (pos < plist.size()) {
        size_t c = plist.find('\n', pos);
        if (c == std::string::npos) c = plist.size();
        std::string path = plist.substr(pos, c - pos);
        pos = c + 1;
        for (const Storage& st : list) {
          bool dup = false;
          for (const Storage& have : job->scope) dup = dup || have.path == st.path;
          if (st.path == path && !dup) job->scope.push_back(st);
        }
      }
    }
    if (job->scope.empty()) {
      Error(res, 400, "No drive to report on");
      return;
    }
    auto lang = req.query.find("lang");  // the language the app shows
    job->lang = ReportLangCode(lang == req.query.end() ? "" : lang->second);
    if (req.query.count("all")) job->title = "All drives";
    for (const Storage& st : job->scope)
      if (!req.query.count("all")) job->title += (job->title.empty() ? "" : ", ") + st.name;
    job->drives.resize(job->scope.size());
    for (size_t i = 0; i < job->scope.size(); i++) {
      // The drive scanned already: no need to scan it again.
      if (g.root && g.phase == Phase::Ready && g.storage.path == job->scope[i].path) {
        AskReportNames(g.root);
        job->from_root.push_back(i);
        job->names_until = time(nullptr) + kReportNamesWait;
      } else {
        job->todo.push_back(i);
      }
    }
    if (!g.games_ready && !g.game_scanner) {
      job->started_count = true;
      StartGamesLocked();
    }
    g.report = std::move(job);
    Log("report start: %zu drives, %zu to scan", g.report->scope.size(), g.report->todo.size());
    PollReportLocked();
    Json(res, 200, ReportStatusJson());
  } else if (p == "/api/report/status") {
    Json(res, 200, ReportStatusJson());
  } else if (p == "/api/report/cancel" && req.method == "POST") {
    if (ReportBusy()) {
      if (g.report->started_count) g.game_scanner.reset();
      g.report.reset();  // stops and waits for its scan
      Log("report cancelled");
    }
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/report" || (p == "/api/report/save" && req.method == "POST")) {
    if (!g.report || g.report->html.empty()) {
      Error(res, 409, "No report is ready");
      return;
    }
    const std::string& name = g.report->name;
    const std::string& html = g.report->html;
    if (p == "/api/report") {
      res.status = 200;
      res.type = "text/html; charset=utf-8";
      res.body = html;
      if (req.query.count("download")) res.headers = "Content-Disposition: attachment; filename=\"" + name + "\"\r\n";
      return;
    }
    // Only a folder from the list, never an arbitrary path.
    auto it = req.query.find("dest");
    std::string dest = it == req.query.end() ? "" : it->second;
    bool ok = false;
    for (const ReportTarget& t : ReportTargets(g_extra)) ok = ok || t.path == dest;
    if (!ok) {
      Error(res, 400, "The report cannot be saved there");
      return;
    }
    std::string path = JoinPath(dest, name);
    std::string tmp = path + ".part";
    bool written = false;
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      written = f && f.write(html.data(), (std::streamsize)html.size()) && f.flush();
    }
    if (!written || std::rename(tmp.c_str(), path.c_str()) != 0) {
      unlink(tmp.c_str());
      Log("report save failed: %s", path.c_str());
      Error(res, 500, "Could not write the file. Is the drive full or read-only?");
      return;
    }
    Log("report saved: %s (%zu bytes)", path.c_str(), html.size());
    Json(res, 200, "{\"ok\":true,\"path\":" + Str(path) + ",\"size\":" + Num(html.size()) + "}");
  } else if (p == "/api/update/install" && req.method == "POST") {
    // Restarting mid-delete or mid-move would leave it half done. One started
    // after this is refused by RefusedForUpdateLocked.
    if (g.phase == Phase::Deleting || g.phase == Phase::Moving) {
      Error(res, 409, "Wait for the delete or move to finish, then update");
      return;
    }
    std::string err;
    if (!StartUpdate(&err)) {
      Error(res, 409, err);
      return;
    }
    Json(res, 200, "{\"ok\":true}");
  } else if (p == "/api/quit" && req.method == "POST") {
    Log("quit requested");
    Json(res, 200, "{\"ok\":true}");
    Stop();
  } else {
    Error(res, 404, "unknown endpoint");
  }
}
