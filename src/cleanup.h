// SPDX-License-Identifier: GPL-3.0-or-later
// Clean Up tab: files and folders on the scanned drive that are likely
// leftovers, each with the reason, in two groups.
//
// Safe: nothing installed needs them.
//   - An installer .pkg on internal storage whose content is installed, by its
//     header: the game (its installed app.pkg is half to twice as big), its
//     update (the installed one is the same version or newer), or the add-on.
//   - Unfinished transfers (.part, .pkg.part, ...) untouched for a day, and
//     ps5upload's temporary files untouched for half an hour.
//   - Log files of 10 MB or more, and crash dumps.
// Check: likely leftovers the user should look at first.
//   - The same installers on a USB or extended drive (often kept on purpose),
//     one whose header can't be read, an update whose version is unknown, a
//     game's installer when the game runs from a backup (mount.lnk).
//   - The PS4 version of a game whose PS5 version is installed too, and the
//     same title twice in homebrew.
//   - Updates, add-ons, home screen info, install data (playgo) and download
//     data of a game that is not installed.
//   - System software update files (.pup).
//   - Playden: a game's files Playden does not list as installed, an
//     unfinished download untouched for a day, staging left from an install.
// Never: saves, protected locations, download0.dat of the YouTube app (the
// Y2JB jailbreak) or of system apps (NPXS), disk images, backports, and what
// sits directly in a folder Kraken Mount scans (it runs .pkg files and game
// folders where they are). The header and Kraken Mount rules follow ps5upload's
// clean-up (github.com/phantomptr/ps5upload, payload/src/cleanup_rules.c).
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
};
PlaydenLibrary ReadPlaydenLibrary();
// Exposed for tests: the library in an installs.json's text.
PlaydenLibrary ParsePlaydenLibrary(const std::string& json);

std::vector<CleanItem> FindCleanup(Node* root, const std::vector<GameTotal>& games, const PlaydenLibrary& playden);

// Exposed for tests: the title ID in a package's header (content ID at 0x40
// of a "\x7FCNT" package), or "".
std::string PkgHeaderTitle(const std::string& header);
