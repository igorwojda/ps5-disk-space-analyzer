// SPDX-License-Identifier: GPL-3.0-or-later
//
// The uninstall is the one Playden's title remover makes
// (playden-ps5 tools/title-remover/main.c): initialize AppInstUtil, act as the
// installer (ShadowMountPlus's authid), then sceAppInstUtilAppUnInstall. The
// console finishes on its own time; the title is gone once no app folder of it
// is left, as Playden checks. An update alone goes the same way through
// sceAppInstUtilAppUnInstallPat, and is gone once no patch folder of it is left;
// an add-on through sceAppInstUtilAppUnInstallAddcont(title ID, label), as
// flatz's ps4_remote_pkg_installer calls it, gone once its folder is. Playden's file formats are from playden-ps5
// (src/runtime/package_installer.cpp, src/installs/install_service.h).
#include "uninstall.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "games.h"
#include "system.h"
#include "tree.h"

#if defined(__PROSPERO__)
#include <ps5/kernel.h>
extern "C" {
int sceAppInstUtilInitialize(void);
int sceAppInstUtilAppUnInstall(const char*);
int sceAppInstUtilAppUnInstallPat(const char*);
int sceAppInstUtilAppUnInstallAddcont(const char* title_id, const char* label);
}
#endif

namespace {

const char kPlaydenAppTitle[] = "FAKE77031";

ConsoleLayout MakeLayout(const std::string& root) {
  ConsoleLayout l;
  l.title_bases = {root + "/user", root + "/mnt/ext0/user", root + "/mnt/ext1/user"};
  l.homebrew = root + "/user/data/homebrew";
  l.playden_app = l.homebrew + "/" + kPlaydenAppTitle;
  l.playden_bottles = root + "/user/data/playden/games";
  l.playden_games = {root + "/user/data/playden-games", root + "/mnt/ext0/playden/games",
                     root + "/mnt/ext1/playden/games"};
  for (int i = 0; i < 8; i++) l.playden_games.push_back(root + "/mnt/usb" + std::to_string(i) + "/playden/games");
  return l;
}

bool HasPrefix(const std::string& p, const std::string& dir) {
  return !dir.empty() && p.compare(0, dir.size(), dir) == 0 && (p.size() == dir.size() || p[dir.size()] == '/');
}

// /data is how the console names /user/data.
std::string Canonical(const std::string& p) {
#if defined(__PROSPERO__)
  if (HasPrefix(p, "/data")) return "/user" + p;
#endif
  return p;
}

void Split(const std::string& path, std::string* parent, std::string* name) {
  size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) {
    parent->clear();
    *name = path;
    return;
  }
  *parent = slash == 0 ? "/" : path.substr(0, slash);
  *name = path.substr(slash + 1);
}

bool IsRealDir(const std::string& p) {
  struct stat st;
  return lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// A game's title (not a system app or a trophy set).
bool IsGameTitle(const std::string& id) {
  return IsTitleId(id) && id.compare(0, 4, "NPXS") != 0 && id.compare(0, 4, "NPWR") != 0;
}

// The title whose folder of this kind ("/app/", "/patch/", ...) `path` is or
// is inside, on any drive, or "".
std::string TitleOfKind(const ConsoleLayout& l, const std::string& path, const char* kind) {
  for (const std::string& b : l.title_bases) {
    std::string dir = b + kind;
    if (path.compare(0, dir.size(), dir) != 0) continue;
    std::string id = path.substr(dir.size(), path.find('/', dir.size()) - dir.size());
    if (IsGameTitle(id)) return id;
  }
  return "";
}

// The game whose install `path` is or is inside: deleting any of it leaves a
// game that no longer starts, so the whole game is uninstalled.
std::string AppTitleOf(const ConsoleLayout& l, const std::string& path) { return TitleOfKind(l, path, "/app/"); }

// The game whose update `path` is or is inside.
std::string UpdateTitleOf(const ConsoleLayout& l, const std::string& path) {
  return TitleOfKind(l, path, "/patch/");
}

// A game's update the system uninstalls: one whose game is installed. An
// update left behind by a game that is gone is only deleted.
std::string UninstallableUpdate(const ConsoleLayout& l, const std::string& path) {
  std::string id = UpdateTitleOf(l, path);
  return !id.empty() && TitleListed(id) ? id : "";
}

// An add-on's label, as its folder is named: letters and digits.
bool IsAddonLabel(const std::string& s) {
  if (s.empty() || s.size() > 32) return false;
  for (char c : s)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  return true;
}

// The add-ons the system uninstalls for `path`: an add-on's folder or
// anything in it, or a game's folder of add-ons (all of them), when the game
// is installed. Add-ons left behind by a game that is gone are only deleted.
std::vector<std::string> UninstallableAddons(const ConsoleLayout& l, const std::string& path, std::string* id) {
  std::vector<std::string> labels;
  *id = TitleOfKind(l, path, "/addcont/");
  if (id->empty() || !TitleListed(*id)) return labels;
  for (const std::string& b : l.title_bases) {
    std::string dir = b + "/addcont/" + *id;
    if (path == dir) {
      if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d))
          if (IsAddonLabel(e->d_name) && IsRealDir(dir + "/" + e->d_name)) labels.push_back(e->d_name);
        closedir(d);
      }
      std::sort(labels.begin(), labels.end());
      return labels;
    }
    if (HasPrefix(path, dir)) {
      size_t at = dir.size() + 1;
      std::string label = path.substr(at, path.find('/', at) - at);
      if (IsAddonLabel(label)) labels.push_back(label);
      return labels;
    }
  }
  return labels;
}

bool IsPlaydenGames(const ConsoleLayout& l, const std::string& parent) {
  return std::find(l.playden_games.begin(), l.playden_games.end(), parent) != l.playden_games.end();
}

// Everything of a title the system removes when it uninstalls it.
std::vector<std::string> SystemFolders(const ConsoleLayout& l, const std::string& id) {
  std::vector<std::string> out;
  for (const std::string& b : l.title_bases)
    for (const char* kind : {"/app/", "/patch/", "/addcont/", "/appmeta/"}) out.push_back(b + kind + id);
  if (!l.title_bases.empty()) out.push_back(l.title_bases[0] + "/appmeta/external/" + id);
  return out;
}

// Every copy of a title's update.
std::vector<std::string> UpdateFolders(const ConsoleLayout& l, const std::string& id) {
  std::vector<std::string> out;
  for (const std::string& b : l.title_bases) out.push_back(b + "/patch/" + id);
  return out;
}

// Every copy of one add-on.
std::vector<std::string> AddonFolders(const ConsoleLayout& l, const std::string& id, const std::string& label) {
  std::vector<std::string> out;
  for (const std::string& b : l.title_bases) out.push_back(b + "/addcont/" + id + "/" + label);
  return out;
}

// True while a folder of this kind ("/app/", "/patch/", "/addcont/") of the
// title (or "<title>/<label>") is on any drive.
bool Listed(const std::string& id, const char* kind) {
  for (const std::string& b : Console().title_bases) {
    struct stat st;
    std::string p = b + kind + id;
    if (lstat(p.c_str(), &st) == 0) return true;
    // A folder that could not be checked is never taken for gone.
    if (errno != ENOENT && errno != ENOTDIR) return true;
  }
  return false;
}

#if defined(__PROSPERO__)
// Runs one of AppInstUtil's uninstalls as the installer, as Playden's title
// remover does: the console refuses anyone else.
template <typename Call>
int AsInstaller(Call uninstall) {
  int err = sceAppInstUtilInitialize();
  if (err) Log("uninstall: sceAppInstUtilInitialize 0x%08X (continuing)", err);
  const uint64_t kAuthidInstaller = 0x4800000000000006ull;
  pid_t me = getpid();
  uint64_t old = kernel_get_ucred_authid(me);
  // Before: this changes the process's credentials in kernel memory, then
  // calls the system installer.
  Log("uninstall: calling the system as the installer (authid 0x%llx -> 0x%llx)", (unsigned long long)old,
      (unsigned long long)kAuthidInstaller);
  kernel_set_ucred_authid(me, kAuthidInstaller);
  err = uninstall();
  kernel_set_ucred_authid(me, old);
  Log("uninstall: back from the system, authid restored");
  return err;
}

// Waits up to a minute for the console to remove what it was asked to.
bool WaitGone(const std::string& id, const char* kind) {
  for (int i = 0; i < 60; i++) {
    if (!Listed(id, kind)) return true;
    sleep(1);
  }
  return false;
}
#endif

bool AllDigits(const std::string& s, size_t from, size_t max) {
  size_t n = s.size() - std::min(from, s.size());
  if (n == 0 || n > max) return false;
  for (size_t i = from; i < s.size(); i++)
    if (s[i] < '0' || s[i] > '9') return false;
  return true;
}

#if !defined(__PROSPERO__)
// What $DSA_UNINSTALL_RESULT makes a computer's simulated title uninstall do
// (for testing): "refuse" removes nothing, "timeout" fails with only the update
// removed so far, "partial" succeeds but leaves the add-ons behind.
bool SimulatedResult(const char* result) {
  const char* want = std::getenv("DSA_UNINSTALL_RESULT");
  return want && !std::strcmp(want, result);
}
#endif

std::string UninstallUnfinished(const std::string& id) {
  return "The console has not finished uninstalling " + id + " yet. Scan again in a minute to check.";
}

std::string UninstallRefused(const std::string& id, int err) {
  char msg[128];
  std::snprintf(msg, sizeof msg, "The console refused to uninstall %s (0x%08X). Nothing of it was deleted.",
                id.c_str(), (unsigned)err);
  return msg;
}

// What Playden's request file takes for a game: a Steam app ID, gog-<id> or local-<uuid>.
bool IsRequestWord(const std::string& w) {
  if (AllDigits(w, 0, 20)) return true;
  if (w.compare(0, 4, "gog-") == 0) return AllDigits(w, 4, 20);
  if (w.compare(0, 6, "local-") == 0)
    return w.size() > 6 && w.size() <= 64 && w.find_first_not_of("0123456789abcdef-", 6) == std::string::npos;
  return false;
}

// Playden names a Steam game by its app ID, the others by their install id.
std::string RequestWord(const std::string& install_id) {
  return install_id.compare(0, 6, "steam-") == 0 ? install_id.substr(6) : install_id;
}

std::string ReadSmall(const std::string& path, size_t limit) {
  std::string s;
  int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return s;
  char buf[1024];
  ssize_t n;
  while (s.size() < limit && (n = read(fd, buf, sizeof buf)) > 0) s.append(buf, (size_t)n);
  close(fd);
  return s;
}

}  // namespace

const ConsoleLayout& Console() {
#if defined(__PROSPERO__)
  static const ConsoleLayout layout = MakeLayout("");
#else
  static const ConsoleLayout layout = [] {
    const char* root = std::getenv("DSA_CONSOLE_ROOT");
    return root && *root ? MakeLayout(root) : ConsoleLayout{};
  }();
#endif
  return layout;
}

bool IsPlaydenTitle(const std::string& id) {
  return id.size() == 9 && id.compare(0, 6, "FAKE78") == 0 && AllDigits(id, 6, 3);
}

std::pair<std::string, std::string> ParsePlaydenOwner(const std::string& text) {
  std::string install, title;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.compare(0, 11, "install_id=") == 0) install = line.substr(11);
    else if (line.compare(0, 9, "title_id=") == 0) title = line.substr(9);
    at = end + 1;
  }
  return {install, title};
}

PlaydenTitles ReadPlaydenTitles(const std::string& homebrew) {
  PlaydenTitles out;
  if (homebrew.empty()) return out;
  DIR* d = opendir(homebrew.c_str());
  if (!d) return out;
  std::vector<std::string> names;
  while (struct dirent* e = readdir(d))
    if (IsPlaydenTitle(e->d_name)) names.push_back(e->d_name);
  closedir(d);
  for (const std::string& name : names) {
    auto owner = ParsePlaydenOwner(ReadSmall(homebrew + "/" + name + "/.playden-title-owner", 4096));
    // The folder must be the title it names: a copied marker is not believed.
    if (!owner.first.empty() && owner.second == name) out[owner.first] = owner.second;
  }
  return out;
}

std::string PlaydenInstallId(const std::string& n) {
  if (n.compare(0, 6, "steam-") == 0 || n.compare(0, 4, "gog-") == 0 || n.compare(0, 6, "local-") == 0) return n;
  return AllDigits(n, 0, 20) ? "steam-" + n : "";
}

PlaydenFolder PlaydenFolderOf(const std::string& raw, const PlaydenTitles& titles) {
  const ConsoleLayout& l = Console();
  std::string parent, name;
  Split(Canonical(raw), &parent, &name);
  PlaydenFolder f;
  std::string install;
  if (IsPlaydenGames(l, parent)) {
    install = PlaydenInstallId(name);
    f.category = "Game";
  } else if (!l.playden_bottles.empty() && parent == l.playden_bottles) {
    install = name;  // bottles are named by install id; "<id>.kept" is not one
    f.category = "Saves";
  }
  auto it = install.empty() ? titles.end() : titles.find(install);
  if (it != titles.end()) f.title = it->second;
  return f;
}

DeletePlan PlanDelete(const std::string& raw, const PlaydenTitles& titles) {
  const ConsoleLayout& l = Console();
  DeletePlan plan;
  if (l.title_bases.empty()) return plan;
  const std::string path = Canonical(raw);
  std::string parent, name;
  Split(path, &parent, &name);

  if (HasPrefix(path, l.playden_app) || name == kPlaydenAppTitle) {
    plan.refuse = "This is Playden itself: uninstall it from Playden's settings.";
    return plan;
  }
  // A title's main folder, or anything in it: uninstalled, never deleted by hand.
  std::string app = AppTitleOf(l, path);
  if (!app.empty()) {
    plan.uninstall = app;
    plan.system_removes = SystemFolders(l, app);
    if (IsPlaydenTitle(app)) plan.also.push_back(l.homebrew + "/" + app);
    return plan;
  }
  // A game's update, or anything in it: uninstalled, so the game goes back to
  // its first version and the console knows.
  std::string update = UninstallableUpdate(l, path);
  if (!update.empty()) {
    plan.uninstall_update = update;
    plan.system_removes = UpdateFolders(l, update);
    return plan;
  }
  // A game's add-on, or all of them: each uninstalled, the game stays.
  std::string addon_title;
  std::vector<std::string> labels = UninstallableAddons(l, path, &addon_title);
  if (!labels.empty()) {
    plan.addon_title = addon_title;
    plan.addon_labels = labels;
    for (const std::string& label : labels)
      for (const std::string& p : AddonFolders(l, addon_title, label)) plan.system_removes.push_back(p);
    return plan;
  }
  // The folder a Playden title is installed from.
  if (parent == l.homebrew && IsPlaydenTitle(name)) {
    plan.uninstall = name;
    plan.system_removes = SystemFolders(l, name);
    return plan;
  }
  // A Playden game's files: its title goes first, and Playden forgets it.
  if (IsPlaydenGames(l, parent)) {
    std::string install = PlaydenInstallId(name);
    if (install.empty()) return plan;
    for (const std::string& other : l.playden_games)
      if (other != parent && IsRealDir(other + "/" + name)) {
        plan.refuse = "This Playden game's files are on more than one drive: uninstall it in Playden.";
        return plan;
      }
    auto it = titles.find(install);
    if (it != titles.end() && IsPlaydenTitle(it->second)) {
      plan.uninstall = it->second;
      plan.system_removes = SystemFolders(l, it->second);
      plan.also.push_back(l.homebrew + "/" + it->second);
    }
    std::string word = RequestWord(install);
    if (IsRequestWord(word)) plan.playden_forget = word;
  }
  return plan;
}

bool TitleListed(const std::string& id) { return Listed(id, "/app/"); }

bool UpdateListed(const std::string& id) { return Listed(id, "/patch/"); }

std::string UninstallTitle(const std::string& id) {
  if (!TitleListed(id)) return "";
#if defined(__PROSPERO__)
  Log("uninstall %s: starting", id.c_str());
  int err = AsInstaller([&] { return sceAppInstUtilAppUnInstall(id.c_str()); });
  Log("uninstall %s: 0x%08X", id.c_str(), err);
  if (err) return UninstallRefused(id, err);
  return WaitGone(id, "/app/") ? "" : UninstallUnfinished(id);
#else
  // A computer has no system to ask: remove what the console would.
  if (SimulatedResult("refuse")) return UninstallRefused(id, -1);
  if (SimulatedResult("timeout")) {
    for (const std::string& p : UpdateFolders(Console(), id)) RemoveTree(p);
    return UninstallUnfinished(id);
  }
  for (const std::string& p : SystemFolders(Console(), id))
    if (!SimulatedResult("partial") || p.find("/addcont/") == std::string::npos) RemoveTree(p);
  Log("uninstall %s (simulated)", id.c_str());
  return TitleListed(id) ? "Could not remove " + id + "." : "";
#endif
}

std::string UninstallUpdate(const std::string& id) {
  if (!UpdateListed(id)) return "";
#if defined(__PROSPERO__)
  Log("uninstall update %s: starting", id.c_str());
  int err = AsInstaller([&] { return sceAppInstUtilAppUnInstallPat(id.c_str()); });
  Log("uninstall update %s: 0x%08X", id.c_str(), err);
  if (err) {
    char msg[160];
    std::snprintf(msg, sizeof msg,
                  "The console refused to uninstall the update of %s (0x%08X). Nothing of it was deleted.",
                  id.c_str(), (unsigned)err);
    return msg;
  }
  if (WaitGone(id, "/patch/")) return "";
  return "The console has not finished uninstalling the update of " + id + " yet. Scan again in a minute to check.";
#else
  // A computer has no system to ask: remove what the console would.
  for (const std::string& p : UpdateFolders(Console(), id)) RemoveTree(p);
  Log("uninstall update %s (simulated)", id.c_str());
  return UpdateListed(id) ? "Could not remove the update of " + id + "." : "";
#endif
}

bool AddonListed(const std::string& id, const std::string& label) { return Listed(id + "/" + label, "/addcont/"); }

std::string UninstallAddon(const std::string& id, const std::string& label) {
  if (!AddonListed(id, label)) return "";
#if defined(__PROSPERO__)
  Log("uninstall add-on %s %s: starting", id.c_str(), label.c_str());
  int err = AsInstaller([&] { return sceAppInstUtilAppUnInstallAddcont(id.c_str(), label.c_str()); });
  Log("uninstall add-on %s %s: 0x%08X", id.c_str(), label.c_str(), err);
  if (err) {
    char msg[192];
    std::snprintf(msg, sizeof msg,
                  "The console refused to uninstall add-on %s of %s (0x%08X). Nothing of it was deleted.",
                  label.c_str(), id.c_str(), (unsigned)err);
    return msg;
  }
  if (WaitGone(id + "/" + label, "/addcont/")) return "";
  return "The console has not finished uninstalling add-on " + label + " of " + id +
         " yet. Scan again in a minute to check.";
#else
  // A computer has no system to ask: remove what the console would.
  for (const std::string& p : AddonFolders(Console(), id, label)) RemoveTree(p);
  Log("uninstall add-on %s %s (simulated)", id.c_str(), label.c_str());
  return AddonListed(id, label) ? "Could not remove add-on " + label + " of " + id + "." : "";
#endif
}

bool AskPlaydenToForget(const std::string& game) {
  if (!IsRequestWord(game)) return false;
  const std::string& app = Console().playden_app;
  if (app.empty() || !IsRealDir(app)) return true;  // no Playden: nothing to tell
  // Real folders all the way and a plain file with one name: a link anywhere
  // would send the line elsewhere.
  std::string dev = app + "/dev";
  if (mkdir(dev.c_str(), 0777) == 0) chmod(dev.c_str(), 0777);  // Playden deletes the file once read
  else if (errno != EEXIST) return false;
  if (!IsRealDir(dev)) return false;
  int fd = open((dev + "/install-request.txt").c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0666);
  if (fd < 0) return false;
  struct stat st;
  bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1;
  std::string line = "uninstall " + game + "\n";
  if (ok) {
    fchmod(fd, 0666);  // Playden runs as another user
    ok = write(fd, line.data(), line.size()) == (ssize_t)line.size();
  }
  ok = close(fd) == 0 && ok;
  Log("playden request \"uninstall %s\": %s", game.c_str(), ok ? "written" : "failed");
  return ok;
}

bool GoesWithUninstall(const std::string& raw, const DeletePlan& plan) {
  const std::string path = Canonical(raw);
  auto holds = [&](const std::string& dir) { return HasPrefix(path, dir); };
  return std::any_of(plan.system_removes.begin(), plan.system_removes.end(), holds) ||
         std::any_of(plan.also.begin(), plan.also.end(), holds);
}

std::string RemovedWithTitle(const std::string& raw) {
  const ConsoleLayout& l = Console();
  const std::string path = Canonical(raw);
  for (const char* kind : {"/app/", "/patch/", "/addcont/", "/appmeta/", "/appmeta/external/"}) {
    std::string id = TitleOfKind(l, path, kind);
    if (id.empty()) continue;
    for (const std::string& p : SystemFolders(l, id))
      if (HasPrefix(path, p)) return id;
  }
  return "";
}

std::string UninstallWarning(const std::string& raw) {
  const ConsoleLayout& l = Console();
  if (l.title_bases.empty()) return "";
  const std::string path = Canonical(raw);
  std::string parent, name;
  Split(path, &parent, &name);
  std::string app = AppTitleOf(l, path);
  if (IsPlaydenTitle(app) || (parent == l.homebrew && IsPlaydenTitle(name)))
    return "Removes this Playden game's PS5 title through the console. Its files stay, and Playden offers "
           "to finish its setup again.";
  if (!app.empty())
    return IsAppTitle(app)
               ? "Uninstalls the app through the console, as the home screen does: its update and add-ons go too. "
                 "Saves stay."
               : "Uninstalls the game through the console, as the home screen does: its update and add-ons go too. "
                 "Saves stay.";
  std::string update = UninstallableUpdate(l, path);
  if (!update.empty())
    return IsAppTitle(update)
               ? "Uninstalls the update through the console: the app stays, back to its first version. Saves stay."
               : "Uninstalls the update through the console: the game stays, back to its first version. Saves stay.";
  std::string addon_title;
  size_t addons = UninstallableAddons(l, path, &addon_title).size();
  if (addons == 1) return "Uninstalls the add-on through the console: the game stays. Saves stay.";
  if (addons > 1) return "Uninstalls the game's add-ons through the console: the game stays. Saves stay.";
  if (IsPlaydenGames(l, parent) && !PlaydenInstallId(name).empty())
    return "Uninstalls this Playden game: its PS5 title goes through the console, and Playden is told to "
           "forget it. Saves stay.";
  if (parent == l.playden_bottles) return "A Playden game's Windows folder: its saves are in it.";
  return "";
}
