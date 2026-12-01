// SPDX-License-Identifier: GPL-3.0-or-later
// Clean Up tab: files and folders on the scanned drive that are likely
// leftovers, each with the reason, in two groups.
//
// Safe: nothing installed needs them.
//   - An installer .pkg on internal storage whose content is installed, by its
//     header: the game (its installed app.pkg is half to twice as big and not
//     a link), its update (the installed one is the same version or newer), or
//     the add-on.
//   - Unfinished transfers (.part, .pkg.part, .crdownload) untouched for a day,
//     ps5upload's unfinished uploads (.ava-part) untouched for a week (it stops
//     resuming them then), and its temporary files untouched for an hour.
//   - Log files of 10 MB or more not written in the last hour, crash dumps, and
//     the core dump payload's coredumps folder.
// Check: likely leftovers the user should look at first.
//   - The same installers on a USB or extended drive (often kept on purpose),
//     one whose header can't be read, an update whose version is unknown, a
//     game's installer when the game runs from a backup (mount.lnk) or its
//     app.pkg is a link, and any installer whose installed app.pkg, patch.pkg
//     or ac.pkg was written in the last hour (an install may still be running),
//     and one directly in /data/homebrew or /data/etaHEN/games (game loaders
//     such as ShadowMountPlus forks run packages from there).
//   - The PS4 version of a game when a PS5 game of the same name is installed
//     (a remake can share the name), and the same game twice in homebrew.
//   - Updates, add-ons, home screen info, install data (playgo) and download
//     data of a game that is not installed: no app folder on any drive (also
//     <ext drive>/ps5/user/app) and not ready in Playden.
//   - System software update files (.pup), .partial downloads ps5upload could
//     still finish, .tmp files, and big logs written in the last hour (their
//     space comes back only when the program writing them closes them).
//   - Playden: a game's files Playden does not list as installed, an
//     unfinished download untouched for a day, staging left from an install
//     (not one Playden is preparing, registering or removing now).
// Never: saves, protected locations, download0.dat of the YouTube app (the
// Y2JB jailbreak) or of system apps (NPXS), disk images, backports, what
// sits directly in a folder Kraken Mount scans (it runs .pkg files and game
// folders where they are), a .pkg an installed game, update or add-on is
// (PS4Mount links app.pkg, patch.pkg and ac.pkg to the package it runs), a
// license-only or unknown kind of package, split packages (.pkg.part0), a
// .partial with its ps5upload .partial.json, and LevelDB/RocksDB data
// (000123.log). The header and Kraken Mount rules follow ps5upload's clean-up
// (github.com/phantomptr/ps5upload, payload/src/cleanup_rules.c).
#pragma once

#include <set>
#include <string>
#include <vector>

#include "games.h"
#include "tree.h"

struct CleanItem {
  Node* node = nullptr;
  bool safe = false;
  std::string reason;  // shown under the name
  std::string title;   // the game's title ID it belongs to, or ""
};

// Playden's library (<data>/playden/runtime-state/installs.json): the
// installs it has ready, which count as installed.
struct PlaydenLibrary {
  bool read = false;               // the file was there and had a list
  std::set<std::string> titles;    // FAKE78024
  std::set<std::string> paths;     // each game's files: /data/playden-games/2610
  std::set<std::string> known;     // every install id it lists, in any state
  std::set<std::string> busy;      // install ids it is installing or removing now: their staging is in use
};
PlaydenLibrary ReadPlaydenLibrary();
// Exposed for tests: the library in an installs.json's text.
PlaydenLibrary ParsePlaydenLibrary(const std::string& json);

std::vector<CleanItem> FindCleanup(Node* root, const std::vector<GameTotal>& games, const PlaydenLibrary& playden);

// Exposed for tests: the title ID in a package's header (content ID at 0x40
// of a "\x7FCNT" package), or "".
std::string PkgHeaderTitle(const std::string& header);
