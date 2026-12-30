// SPDX-License-Identifier: GPL-3.0-or-later
// Game names and icons for folders named after a title ID (PPSA01325, CUSA00207),
// and the space each game takes across all its folders.
#pragma once

#include <pthread.h>
#include <sys/stat.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// True for a name like "PPSA01325": four capital letters and five digits.
bool IsTitleId(const std::string& name);

struct GameInfo {
  std::string title;  // "" when the name is not known (yet)
  // The title is from the name cache (a game seen before, or online), not the
  // game's own param.json: the game may not be installed.
  bool online = false;
  std::string icon;   // path of icon0.png, or of a dump holding the cover (ReadGameIcon), "" when none
  std::string kind;   // AppKindFromParamJson(), "game" without a param.json
  std::string platform;  // "PS5" (param.json, PPSA), "PS4" (param.sfo, CUSA) or ""
};

// Looks the title up once and caches it. `folder` is the folder being shown,
// whose own sce_sys/ is the last place searched (homebrew on USB drives); a
// folder not seen before is still read when the cached title lacks its own
// name or icon.
// A name read there is kept in AppGameNames(); a title with none takes its
// name from there, which may come in later (looked up online).
GameInfo LookupGame(const std::string& id, const std::string& folder);

// A game's title ID inside a longer name, as game dumps and packages are
// named ("PPSA02100-app", "Indiana Jones [PPSA26786]", "PPSA24913-app0.pkg"),
// or "". System apps (NPXS) and trophy sets (NPWR) are not games.
std::string EmbeddedGameId(const std::string& name);

// The title an entry is named by or after, for showing the game's name next
// to it: a folder named by its title ID (also a system app's, NPXS40087), or
// any entry with a game's title ID inside its name ("PPSA24913-app0.pkg",
// "EP1004-PPSA38500_00-GRANDTHEFTAUTO00", "PPSA05496_00"). "" when none.
std::string GameIdOf(const std::string& name, bool dir);

// Forget cached lookups, so a rescan sees newly installed games.
void ClearGameCache();

class GameDump;
// What the dump of game `id` at `path` (a .pkg or disk image, GameDump)
// says: its name is kept in AppGameNames(), so the game keeps it after the
// dump is deleted; its cover is read from the dump whenever it is shown
// (LookupGame() gives the dump's path as the icon). A dump that holds
// another game than `id` is ignored.
void LearnFromDump(const std::string& id, const std::string& path, const GameDump& dump);

// The PNG at GameInfo::icon: an icon0.png, or the cover inside a dump.
bool ReadGameIcon(const std::string& icon, std::string* png);

// ---------------------------------------------------------------- game data

// One folder a game owns: /user/app/PPSA01325, .../savedata_prospero/PPSA01325, ...
struct GamePart {
  std::string category;  // "Game", "Update", "Add-ons", "Saves", "Captures", "Metadata", ...
  std::string path;
  std::string volume;    // storage name, "Internal storage"
  uint64_t size = 0;
  uint64_t files = 0;
  int64_t mtime = 0;     // newest modification time inside (Unix seconds)
  bool error = false;    // could not be read completely
  bool dir = true;       // a folder; false for a file (a .pkg or disk image dump)
};

struct GameTotal {
  std::string id;        // title ID
  uint64_t size = 0;
  uint64_t files = 0;
  std::vector<GamePart> parts;  // biggest first
};

struct GameRoot {
  std::string path;    // where to look: a volume root
  std::string volume;  // its name
};

// A folder that belongs to a game though it is not named after it (a Playden
// game's files, named by store ID).
struct GameFolder {
  std::string id;        // title ID
  std::string category;  // GamePart::category
};

// Finds every folder named after a game's title ID on the given volumes, and
// the folders given by path, and adds them up per game. Runs on its own
// thread; poll Done().
class GameScanner {
 public:
  ~GameScanner();
  void Start(const std::vector<GameRoot>& roots, const std::vector<std::string>& skip,
             const std::map<std::string, GameFolder>& named = {});
  void Cancel() { cancel_ = true; }
  bool Done() const { return done_.load(); }
  std::vector<GameTotal> Take();  // biggest first; valid once Done()

 private:
  static void* ThreadMain(void* self);
  void Find(const std::string& dir, const GameRoot& root, int depth, uint64_t dev);
  void Measure(const std::string& path, uint64_t dev, const std::string& id, GamePart* part);
  uint64_t NewBytes(const struct stat& st, const std::string& id);

  pthread_t thread_{};
  bool started_ = false;
  std::vector<GameRoot> roots_;
  std::vector<std::string> skip_;
  std::map<std::string, GameFolder> named_;
  std::vector<std::pair<std::string, GamePart>> found_;  // (title ID, part)
  // title ID -> (dev, ino) of its files with other hard links counted so far
  std::map<std::string, std::set<std::pair<uint64_t, uint64_t>>> links_;
  std::vector<GameTotal> result_;
  long long logged_ = 0;  // LogDue
  unsigned read_errors_ = 0;
  uint64_t seen_ = 0;     // entries looked at, to pace the clock reads
  std::atomic<bool> done_{false};
  std::atomic<bool> cancel_{false};
};

// What a folder holding a title ID's data is for, from where it sits.
std::string GameCategory(const std::string& path);
// The category of an entry whose name only contains a title ID
// ("EP9000-PPSA15508_00.rif", "PPSA02100-app"): its system folder's kind of
// data, else a game dump.
std::string EmbeddedIdCategory(const std::string& path);

// `p` with /data read as /user/data (how the console names it) and no trailing '/'.
std::string UserPath(std::string p);
// What game `id` runs from when ShadowMountPlus started it from a dump: the
// paths its app folder's mount_img.lnk (a disk image) and mount.lnk (a
// folder) name, /data read as /user/data. Empty for a game run from its own
// install.
std::vector<std::string> GameSources(const std::string& id);
// True for an app (a media or homebrew app, the Apps tab), false for a game
// or a title not known.
bool IsAppTitle(const std::string& id);
// The title ID of the game that runs from `path` (GameSources), or "".
std::string GameRunsFrom(const std::string& path);
// What a game dump at `path` of game `id` is: "Game image" (the game runs
// from it), "Installer" (a .pkg) or "Game dump".
std::string DumpCategory(const std::string& id, const std::string& path, bool dir);
