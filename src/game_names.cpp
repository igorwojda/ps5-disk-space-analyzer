// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_names.h"

#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "system.h"

namespace {

// A title no source knows is asked again after this long: new games show up online.
const int64_t kRetryMissSec = 7 * 24 * 60 * 60;
// A title that could not be asked (offline, a site down) is asked again after this long.
const int64_t kRetryFailSec = 5 * 60;
// A scan names many titles at once: the worker waits this long to take them together.
const auto kBatchWait = std::chrono::milliseconds(500);

const char* const kTitleListUrl = "https://raw.githubusercontent.com/andshrew/PlayStation-Titles/main/";

#if defined(__PROSPERO__)
const char* const kDir = "/data/disk-space-analyzer";
const char* const kFile = "/data/disk-space-analyzer/game-names.tsv";
#else
const char* const kDir = nullptr;
const char* const kFile = "";  // computer: for this run only, like the settings
#endif

// Only store titles are online: PPSA (PS5) and CUSA (PS4), every region.
// Other IDs on a console are homebrew, Playden's titles or system apps.
bool IsStoreTitle(const std::string& id) {
  if (id.size() != 9 || (id.compare(0, 4, "PPSA") != 0 && id.compare(0, 4, "CUSA") != 0)) return false;
  for (size_t i = 4; i < 9; i++)
    if (id[i] < '0' || id[i] > '9') return false;
  return true;
}

std::string Trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// One line of the cache file per title: no tabs or line breaks inside a name.
std::string Clean(const std::string& s) {
  std::string o = s;
  for (char& c : o)
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  return Trim(o);
}

void AppendUtf8(std::string& o, uint32_t c) {
  if (c < 0x80) {
    o += (char)c;
  } else if (c < 0x800) {
    o += (char)(0xC0 | (c >> 6));
    o += (char)(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    o += (char)(0xE0 | (c >> 12));
    o += (char)(0x80 | ((c >> 6) & 0x3F));
    o += (char)(0x80 | (c & 0x3F));
  } else if (c < 0x110000) {
    o += (char)(0xF0 | (c >> 18));
    o += (char)(0x80 | ((c >> 12) & 0x3F));
    o += (char)(0x80 | ((c >> 6) & 0x3F));
    o += (char)(0x80 | (c & 0x3F));
  }
}

// &amp; &#039; &#x2122; ... as text.
std::string DecodeHtml(const std::string& s) {
  static const struct {
    const char* name;
    const char* text;
  } kNamed[] = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}};
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    size_t semi = s[i] == '&' ? s.find(';', i) : std::string::npos;
    if (semi == std::string::npos || semi - i > 10) {
      o += s[i];
      continue;
    }
    std::string ent = s.substr(i + 1, semi - i - 1);
    bool done = false;
    if (ent.size() > 1 && ent[0] == '#') {
      bool hex = ent[1] == 'x' || ent[1] == 'X';
      char* end = nullptr;
      unsigned long c = std::strtoul(ent.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
      if (end && *end == 0 && c > 0) {
        AppendUtf8(o, (uint32_t)c);
        done = true;
      }
    } else {
      for (const auto& n : kNamed)
        if (ent == n.name) {
          o += n.text;
          done = true;
        }
    }
    if (done) i = semi;
    else o += s[i];
  }
  return o;
}

}  // namespace

// ---------------------------------------------------------------- parsing

std::string GameNames::NameFromPatchesPage(const std::string& id, const std::string& html) {
  size_t a = html.find("<title>");
  size_t b = a == std::string::npos ? a : html.find("</title>", a);
  if (b == std::string::npos) return "";
  std::string t = Trim(DecodeHtml(html.substr(a + 7, b - a - 7)));
  // "PPSA01325: ASTRO's PLAYROOM", "CUSA00207: Bloodborne™ | ORBISPatches.com".
  // An unknown title gets an error page ("Oh no... 404 :(", "Patch Installer").
  if (t.compare(0, id.size() + 1, id + ":") != 0) return "";
  t = t.substr(id.size() + 1);
  size_t bar = t.rfind(" | ");
  if (bar != std::string::npos && t.find("Patches", bar) != std::string::npos) t.resize(bar);
  t = Clean(t);
  return t.size() > 200 ? "" : t;
}

std::string GameNames::NameFromTitleList(const std::string& id, const std::string& tsv) {
  // Rows start with the title ID and its suffix: "PPSA01325_00\t10000229\tASTRO's PLAYROOM\t...".
  std::string key = id + "_";
  for (size_t p = tsv.find(key); p != std::string::npos; p = tsv.find(key, p + 1)) {
    if (p > 0 && tsv[p - 1] != '\n') continue;
    size_t end = tsv.find('\n', p);
    std::string line = tsv.substr(p, end == std::string::npos ? std::string::npos : end - p);
    size_t t1 = line.find('\t');
    size_t t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
    size_t t3 = t2 == std::string::npos ? t2 : line.find('\t', t2 + 1);
    if (t2 == std::string::npos) continue;
    std::string name = Clean(line.substr(t2 + 1, t3 == std::string::npos ? std::string::npos : t3 - t2 - 1));
    if (!name.empty()) return name;
  }
  return "";
}

// ---------------------------------------------------------------- the store

GameNames::GameNames(std::string file, Fetch fetch) : file_(std::move(file)), fetch_(std::move(fetch)) { Load(); }

GameNames::~GameNames() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (started_) pthread_join(thread_, nullptr);
}

std::string GameNames::Name(const std::string& id) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = entries_.find(id);
  if (it != entries_.end()) {
    if (!it->second.name.empty()) return it->second.name;
    if ((int64_t)std::time(nullptr) - it->second.time < kRetryMissSec) return "";
  }
  if (!IsStoreTitle(id) || !fetch_ || asked_.count(id)) return "";
  auto failed = failed_.find(id);
  if (failed != failed_.end()) {
    if ((int64_t)std::time(nullptr) - failed->second < kRetryFailSec) return "";
    failed_.erase(failed);
  }
  asked_.insert(id);
  queue_.push_back(id);
  StartLocked();
  cv_.notify_all();
  return "";
}

void GameNames::Remember(const std::string& id, const std::string& name) {
  std::string n = Clean(name);
  if (id.empty() || n.empty()) return;
  std::lock_guard<std::mutex> lock(mu_);
  Entry& e = entries_[id];
  if (e.name == n && e.source == "game") return;
  e = Entry{n, "game", (int64_t)std::time(nullptr)};
  dirty_ = true;
  // Written by the worker, not on the page's request.
  StartLocked();
  cv_.notify_all();
}

bool GameNames::Pending() {
  std::lock_guard<std::mutex> lock(mu_);
  return busy_ || !queue_.empty();
}

void GameNames::StartLocked() {
  if (started_) return;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  started_ = pthread_create(&thread_, &attr, ThreadMain, this) == 0;
  pthread_attr_destroy(&attr);
  if (!started_) {
    Log("game names: no worker thread, names are not looked up online");
    queue_.clear();
  }
}

void* GameNames::ThreadMain(void* self) {
  LogThread("names");
  static_cast<GameNames*>(self)->Run();
  return nullptr;
}

void GameNames::Run() {
  std::unique_lock<std::mutex> lock(mu_);
  for (;;) {
    cv_.wait(lock, [&] { return stop_ || !queue_.empty() || dirty_; });
    if (stop_) return;
    if (!queue_.empty()) {
      busy_ = true;
      if (cv_.wait_for(lock, kBatchWait, [&] { return stop_; })) return;
      std::vector<std::string> ids;
      ids.swap(queue_);
      lock.unlock();
      std::vector<Found> found = LookUp(ids);
      lock.lock();
      for (Found& f : found) {
        asked_.erase(f.id);
        Entry& e = entries_[f.id];
        if (e.source == "game") continue;  // the game's own name, read meanwhile
        e = std::move(f.entry);
        dirty_ = true;
      }
      // Not answered (offline, a site down): asked again a while later.
      const int64_t now = (int64_t)std::time(nullptr);
      for (const std::string& id : ids)
        if (asked_.erase(id)) failed_[id] = now;
      busy_ = !queue_.empty();
    }
    if (dirty_) {
      dirty_ = false;
      std::map<std::string, Entry> copy = entries_;
      lock.unlock();
      Save(copy);
      lock.lock();
    }
  }
}

std::vector<GameNames::Found> GameNames::LookUp(const std::vector<std::string>& ids) {
  const int64_t now = (int64_t)std::time(nullptr);
  std::vector<Found> out;

  // 1. The title's own page: small, and has titles out this week.
  HttpsRequest page;
  page.max_bytes = 2 << 20;
  page.connect_timeout = 10;
  page.timeout = 20;
  std::vector<std::string> left;
  std::set<std::string> unknown;  // the site answered that it has no such title
  bool down = false;
  for (const std::string& id : ids) {
    if (down) {
      left.push_back(id);
      continue;
    }
    std::string site = id.compare(0, 4, "PPSA") == 0 ? "prosperopatches" : "orbispatches";
    HttpsResponse res;
    bool ok = fetch_("https://" + site + ".com/" + id, page, &res);
    std::string name = ok ? NameFromPatchesPage(id, res.body) : "";
    if (!name.empty()) {
      out.push_back({id, {name, site, now}});
      continue;
    }
    if (ok || res.status == 404) {
      unknown.insert(id);
    } else {
      // Down or offline: the others would only wait for it too.
      Log("game names: %s.com: %s", site.c_str(), res.error.c_str());
      down = true;
    }
    left.push_back(id);
  }
  if (left.empty()) return out;

  // 2. The fallback: every title of a console in one list (a few MB).
  for (const char* list : {"PS5_Titles.tsv", "PS4_Titles.tsv"}) {
    bool ps5 = std::strcmp(list, "PS5_Titles.tsv") == 0;
    std::vector<std::string> mine;
    for (const std::string& id : left)
      if ((id.compare(0, 4, "PPSA") == 0) == ps5) mine.push_back(id);
    if (mine.empty()) continue;
    HttpsRequest big;
    big.max_bytes = 32 << 20;
    big.connect_timeout = 10;
    big.timeout = 180;
    HttpsResponse res;
    bool ok = fetch_(std::string(kTitleListUrl) + list, big, &res);
    if (!ok) Log("game names: %s: %s", list, res.error.c_str());
    for (const std::string& id : mine) {
      std::string name = ok ? NameFromTitleList(id, res.body) : "";
      if (!name.empty()) out.push_back({id, {name, "playstation-titles", now}});
      // Neither knows it: asked again in a week. Otherwise on the next run.
      else if (ok && unknown.count(id)) out.push_back({id, {"", "none", now}});
    }
  }
  return out;
}

// ---------------------------------------------------------------- the file

// "# ..." comments, then one title per line: ID, name, source, time.
void GameNames::Load() {
  if (file_.empty()) return;
  std::ifstream in(file_, std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::vector<std::string> col;
    std::stringstream ss(line);
    std::string c;
    while (std::getline(ss, c, '\t')) col.push_back(c);
    if (col.size() < 4 || col[0].empty()) continue;
    entries_[col[0]] = Entry{Clean(col[1]), col[2], std::strtoll(col[3].c_str(), nullptr, 10)};
  }
}

// A new file next to the old one, then swapped in: a crash never leaves half a file.
void GameNames::Save(const std::map<std::string, Entry>& entries) {
  if (file_.empty()) return;
  if (kDir && file_ == kFile) mkdir(kDir, 0755);
  std::string tmp = file_ + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "w");
  if (!f) {
    Log("game names: cannot write %s", tmp.c_str());
    return;
  }
  std::fputs("# Disk Space Analyzer: game names by title ID\n# title ID\tname\tsource\ttime\n", f);
  for (const auto& kv : entries)
    std::fprintf(f, "%s\t%s\t%s\t%lld\n", kv.first.c_str(), kv.second.name.c_str(), kv.second.source.c_str(),
                 (long long)kv.second.time);
  bool ok = std::fflush(f) == 0;
  ok = std::fclose(f) == 0 && ok;
  if (!ok || std::rename(tmp.c_str(), file_.c_str()) != 0) {
    Log("game names: cannot save %s", file_.c_str());
    std::remove(tmp.c_str());
  }
}

GameNames& AppGameNames() {
  // Never destroyed: exiting does not wait for a lookup in flight.
  static GameNames* names = new GameNames(kFile, HttpsGet);
  return *names;
}
