// SPDX-License-Identifier: GPL-3.0-or-later
// Game names and icons for folders named after a title ID (PPSA01325, CUSA00207),
// and the space each game takes across all its folders.
#pragma once

#include <pthread.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// True for a name like "PPSA01325": four capital letters and five digits.
bool IsTitleId(const std::string& name);

struct GameInfo {
  std::string title;  // "" when the name is not known (yet)
  // The title is from the name cache (a game seen before, or online), not the
  // game's own param.json: the game may not be installed.
  bool online = false;
  std::string icon;   // path of icon0.png (or of a cover read from a .pkg), "" when none
  std::string kind;   // AppKindFromParamJson(), "game" without a param.json
  std::string platform;  // "PS5" (param.json, PPSA), "PS4" (param.sfo, CUSA) or ""
};

// Looks the title up once and caches it. `folder` is the folder being shown,
// whose own sce_sys/ is the last place searched (homebrew on USB drives).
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

// True for a name ending in ".pkg", any case.
bool IsPkgName(const std::string& name);

// Reads a package dump of game `id` (PkgFile): its name goes to
// AppGameNames() and its cover to the app's data folder, where
// LookupGame() finds both, also after the package is deleted. A package
// that holds another game than `id` is ignored.
void LearnFromPkg(const std::string& id, const std::string& path);

// Exposed for tests: the title in a param.json / param.sfo, or "".
std::string TitleFromParamJson(const std::string& json);
std::string TitleFromParamSfo(const std::string& sfo);
// What a param.json describes: "webapp" (a homebrew tile that opens the
// browser on a payload's local web server: deeplinkUri http://127.0.0.1:...),
// "app" (applicationCategoryType not 0: YouTube, Twitch) or "game".
std::string AppKindFromParamJson(const std::string& json);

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
  void Measure(const std::string& path, uint64_t dev, GamePart* part);

  pthread_t thread_{};
  bool started_ = false;
  std::vector<GameRoot> roots_;
  std::vector<std::string> skip_;
  std::map<std::string, GameFolder> named_;
  std::vector<std::pair<std::string, GamePart>> found_;  // (title ID, part)
  std::vector<GameTotal> result_;
  std::atomic<bool> done_{false};
  std::atomic<bool> cancel_{false};
};

// What a folder holding a title ID's data is for, from where it sits.
std::string GameCategory(const std::string& path);
// The category of an entry whose name only contains a title ID
// ("EP9000-PPSA15508_00.rif", "PPSA02100-app"): its system folder's kind of
// data, else a game dump.
std::string EmbeddedIdCategory(const std::string& path);
