// SPDX-License-Identifier: GPL-3.0-or-later
// Game names by title ID, also for games that are not installed: their
// saves, updates, add-ons and licenses are still named by title ID only.
//
// Where a name comes from, first found wins:
//   1. a game's own metadata: LookupGame() passes every name it reads from
//      an installed game, and LearnFromDump() every name in a .pkg or disk
//      image dump, to Remember(), so a game seen once keeps its name after
//      it is uninstalled or its dump deleted
//   2. the cache file, /data/disk-space-analyzer/game-names.tsv
//   3. online, on a worker thread: the title's page on prosperopatches.com
//      (PS5) or orbispatches.com (PS4), and when that fails, the title list
//      of github.com/andshrew/PlayStation-Titles
// Name() never waits for the network: an unknown title reads "" until its
// lookup is done. A title found nowhere is asked again after a week; one
// that could not be asked (offline, a site down) after five minutes.
#pragma once

#include <pthread.h>

#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "https.h"

class GameNames {
 public:
  // Fetches a URL; HttpsGet in the app, a stub in tests.
  using Fetch = std::function<bool(const std::string& url, const HttpsRequest& req, HttpsResponse* res)>;

  // `file` "" keeps the names for this run only.
  GameNames(std::string file, Fetch fetch);
  ~GameNames();
  GameNames(const GameNames&) = delete;
  GameNames& operator=(const GameNames&) = delete;

  // The name of a game title ID ("PPSA01325"), or "" while it is unknown,
  // in which case it is looked up online.
  std::string Name(const std::string& id);

  // A name read from a game's own param.json / param.sfo (installed or in a dump).
  void Remember(const std::string& id, const std::string& name);

  // Online lookups queued or running: names may still come in.
  bool Pending();

  // Exposed for tests. The name in a prosperopatches.com / orbispatches.com
  // title page ("<title>PPSA01325: ASTRO's PLAYROOM</title>"), or "".
  static std::string NameFromPatchesPage(const std::string& id, const std::string& html);
  // The name in a PlayStation-Titles TSV list (titleId, conceptId, name, ...), or "".
  static std::string NameFromTitleList(const std::string& id, const std::string& tsv);

 private:
  struct Entry {
    std::string name;    // "" when no source knows the title
    std::string source;  // "game" (its own metadata), "prosperopatches", "orbispatches", "playstation-titles", "none"
    int64_t time = 0;    // when it was found (Unix seconds)
  };
  struct Found {
    std::string id;
    Entry entry;
  };

  static void* ThreadMain(void* self);
  void Run();
  void StartLocked();
  std::vector<Found> LookUp(const std::vector<std::string>& ids);
  void Load();
  void Save(const std::map<std::string, Entry>& entries);

  const std::string file_;
  const Fetch fetch_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::map<std::string, Entry> entries_;
  std::vector<std::string> queue_;  // to look up
  std::set<std::string> asked_;     // queued or being looked up
  std::map<std::string, int64_t> failed_;  // could not be asked, and when (Unix seconds)
  bool busy_ = false;               // the worker is looking up
  bool dirty_ = false;              // entries_ changed since the file was written
  bool stop_ = false;
  bool started_ = false;
  pthread_t thread_{};
};

// The app's names, kept in the app's data folder on the console.
GameNames& AppGameNames();
