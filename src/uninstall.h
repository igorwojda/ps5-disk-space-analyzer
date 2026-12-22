// SPDX-License-Identifier: GPL-3.0-or-later
// Deleting what the console or Playden keeps a record of.
//
// A game's main folder (/user/app/<TITLE ID>), or anything in it, is
// uninstalled through the system, as the home screen does, so app.db and the
// home screen forget it; deleting its files by hand leaves a tile that no
// longer starts. Its update (/user/patch/<TITLE ID>), or anything in it, is
// uninstalled through the system too: the game stays, back to its first
// version. Each add-on (/user/addcont/<TITLE ID>/<LABEL>) the same way, one
// at a time. An update or add-on whose game is not installed is only deleted.
//
// Playden (github.com/leolobato/playden-ps5) runs Windows games, each as its
// own PS5 title FAKE78xxx registered from /data/homebrew/FAKE78xxx, with the
// game's files in <drive>/playden/games/<game> (/data/playden-games on
// internal storage). It keeps its own list of installed games: when a game's
// files go, it is asked to forget the install through its request file, or it
// shows the game as waiting for a drive.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Where titles and Playden's games live. PS5 paths on the console; on a
// computer, the same layout below $DSA_CONSOLE_ROOT (for testing), else empty.
struct ConsoleLayout {
  std::vector<std::string> title_bases;    // /user, /mnt/ext0/user (USB extended storage), /mnt/ext1/user (M.2): their app/, patch/, addcont/, appmeta/
  std::string homebrew;                    // /user/data/homebrew
  std::string playden_app;                 // /user/data/homebrew/FAKE77031: Playden itself
  std::string playden_bottles;             // /user/data/playden/games: each game's Windows folder and saves
  std::vector<std::string> playden_games;  // /user/data/playden-games, /mnt/ext1/playden/games, ...
};
const ConsoleLayout& Console();

// FAKE78 and three digits: one of Playden's game titles.
bool IsPlaydenTitle(const std::string& id);

// Playden install id (steam-2610, gog-1207658695, local-<uuid>) -> its PS5
// title (FAKE78024), from <homebrew>/<TITLE>/.playden-title-owner.
using PlaydenTitles = std::map<std::string, std::string>;
PlaydenTitles ReadPlaydenTitles(const std::string& homebrew);
// Exposed for tests: install_id and title_id of a marker's text.
std::pair<std::string, std::string> ParsePlaydenOwner(const std::string& text);

// The install id a folder in a Playden games folder holds ("2610" ->
// "steam-2610"; gog-..., local-... as they are), "" for any other name.
std::string PlaydenInstallId(const std::string& folder_name);

// The Playden game a folder holds: its files or its bottle. title is "" when
// the path is neither, or Playden has no title for the game.
struct PlaydenFolder {
  std::string title;     // FAKE78024
  std::string category;  // "Game" (its files) or "Saves" (its bottle)
};
PlaydenFolder PlaydenFolderOf(const std::string& path, const PlaydenTitles& titles);

// What deleting a path takes besides removing its files.
struct DeletePlan {
  std::string refuse;             // not deleted: why
  std::string uninstall;          // title to uninstall through the system first
  // Title another item of the same delete uninstalls, which takes this path
  // too: the path is only deleted once that uninstall succeeded.
  std::string depends_on;
  std::string uninstall_update;   // title whose update to uninstall through the system first
  // Add-ons to uninstall through the system first: the game's title and
  // each add-on's label (its folder name, the end of its content ID).
  std::string addon_title;
  std::vector<std::string> addon_labels;
  std::vector<std::string> also;  // deleted with it once the title is gone
  std::string playden_forget;     // asks Playden to forget this game once the files are gone
  // What the uninstall removes by itself (its update, add-ons, metadata; an
  // update's uninstall: its folders),
  // and the space each takes (0 when not known) and all of them take.
  std::vector<std::string> system_removes;
  std::vector<uint64_t> system_sizes;
  uint64_t system_bytes = 0;
};
DeletePlan PlanDelete(const std::string& path, const PlaydenTitles& titles);

// True while any copy of the title's app folder is on the console.
bool TitleListed(const std::string& id);

// True while any copy of the title's update folder is on the console.
bool UpdateListed(const std::string& id);

// Uninstalls a title as the home screen does and waits (up to a minute) for
// the console to finish. "" when it is gone, else why not.
std::string UninstallTitle(const std::string& id);

// Uninstalls only a title's update, the same way. "" when it is gone, else why not.
std::string UninstallUpdate(const std::string& id);

// True while any copy of the add-on's folder is on the console.
bool AddonListed(const std::string& id, const std::string& label);

// Uninstalls one add-on of a title, the same way. "" when it is gone, else why not.
std::string UninstallAddon(const std::string& id, const std::string& label);

// Adds "uninstall <game>" to Playden's request file, which Playden reads the
// next time it starts. True when written, or when Playden is not installed.
bool AskPlaydenToForget(const std::string& game);

// True when `path` goes with the title `plan` uninstalls: it is, or is inside,
// a folder that uninstall removes or one deleted with it.
bool GoesWithUninstall(const std::string& path, const DeletePlan& plan);

// The title whose uninstall removes `path` (its app, update, add-on or home
// screen folder, or something in one), or "".
std::string RemovedWithTitle(const std::string& path);

// Non-empty when deleting `path` uninstalls a title, an update or add-ons, or tells Playden.
std::string UninstallWarning(const std::string& path);
