// SPDX-License-Identifier: GPL-3.0-or-later
#include "tree.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <queue>
#include <set>

#include "platform.h"
#include "scan_io.h"
#include "system.h"

// ---------------------------------------------------------------- Node

Node::~Node() {
  for (Node* c : children) delete c;
}

std::string Node::path() const {
  if (!parent) return name;
  std::string p = parent->path();
  if (p.empty() || p.back() != '/') p += '/';
  return p + name;
}

bool Node::isAncestorOf(const Node* n) const {
  for (; n; n = n->parent)
    if (n == this) return true;
  return false;
}

static bool BySizeDesc(const Node* a, const Node* b) {
  if (a->size != b->size) return a->size > b->size;
  return a->name < b->name;
}

void ResortUp(Node* n) {
  for (; n && n->parent; n = n->parent) {
    auto& v = n->parent->children;
    std::stable_sort(v.begin(), v.end(), BySizeDesc);
  }
}

void Detach(Node* n) {
  Node* p = n->parent;
  if (p) {
    for (Node* a = p; a; a = a->parent) {
      a->size -= std::min(a->size, n->size);
      a->files -= std::min(a->files, n->files);
    }
    auto& v = p->children;
    v.erase(std::remove(v.begin(), v.end(), n), v.end());
    ResortUp(p);
  }
  n->parent = nullptr;
}

void Attach(Node* n, Node* dir) {
  n->parent = dir;
  dir->children.push_back(n);
  for (Node* a = dir; a; a = a->parent) {
    a->size += n->size;
    a->files += n->files;
    a->mtime = std::max(a->mtime, n->mtime);
  }
  ResortUp(n);
}

void DetachAndFree(Node* n) {
  Detach(n);
  delete n;
}

void RecountHardLinks(Node* root) {
  std::map<std::pair<uint64_t, uint64_t>, Node*> counted;  // (dev, ino) -> the name to count it at
  std::vector<std::pair<Node*, uint64_t>> changes;         // name, its new size
  std::vector<Node*> stack{root};
  while (!stack.empty()) {
    Node* n = stack.back();
    stack.pop_back();
    for (Node* c : n->children) stack.push_back(c);
    if (!n->link) continue;
    auto [it, first] = counted.try_emplace({n->link->dev, n->link->ino}, n);
    if (first || n->size == 0) continue;
    if (it->second->size == 0) it->second = n;
    else changes.emplace_back(n, 0);
  }
  for (auto& [key, n] : counted)
    if (n->size == 0 && n->link->bytes > 0) changes.emplace_back(n, n->link->bytes);

  std::set<Node*> folders;  // each sorted once, however many links changed in it
  for (auto& [n, size] : changes) {
    for (Node* a = n->parent; a; a = a->parent) {
      a->size = a->size - std::min(a->size, n->size) + size;
      folders.insert(a);
    }
    n->size = size;
  }
  for (Node* f : folders) std::stable_sort(f->children.begin(), f->children.end(), BySizeDesc);
}

// ---------------------------------------------------------------- Index

void Index::Add(Node* subtree) {
  std::vector<Node*> stack{subtree};
  while (!stack.empty()) {
    Node* n = stack.back();
    stack.pop_back();
    n->id = base_ + (uint32_t)v_.size();
    v_.push_back(n);
    for (Node* c : n->children) stack.push_back(c);
  }
}

void Index::Remove(Node* subtree) {
  std::vector<Node*> stack{subtree};
  while (!stack.empty()) {
    Node* n = stack.back();
    stack.pop_back();
    if (Get(n->id) == n) v_[n->id - base_] = nullptr;
    for (Node* c : n->children) stack.push_back(c);
  }
}

// ---------------------------------------------------------------- helpers

static std::string Join(const std::string& dir, const char* name) {
  std::string p = dir;
  if (p.empty() || p.back() != '/') p += '/';
  return p + name;
}

// The file behind a name with other hard links, null for any other entry.
static std::unique_ptr<HardLink> LinkOf(const struct stat& st) {
  if (!S_ISREG(st.st_mode) || st.st_nlink <= 1) return nullptr;
  return std::make_unique<HardLink>(HardLink{(uint64_t)st.st_dev, (uint64_t)st.st_ino, DiskBytes(st)});
}

static bool StartThread(pthread_t* t, void* (*fn)(void*), void* arg) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  // Deep trees recurse; give the walker a roomy stack.
  pthread_attr_setstacksize(&attr, 4 * 1024 * 1024);
  bool ok = pthread_create(t, &attr, fn, arg) == 0;
  pthread_attr_destroy(&attr);
  return ok;
}

// One entry as lstat saw it, in 8 bytes to keep big scans small: a hash of its
// type, identity, size and modification time to the nanosecond. Never 0.
static uint64_t StampOf(const struct stat& st) {
#if defined(__APPLE__)
  const struct timespec& m = st.st_mtimespec;
#else
  const struct timespec& m = st.st_mtim;
#endif
  // An empty file has no data to lose, and on exFAT no lasting number either.
  bool empty = S_ISREG(st.st_mode) && st.st_size == 0;
  uint64_t h = 0;
  for (uint64_t v : {(uint64_t)(st.st_mode & S_IFMT), (uint64_t)st.st_dev, empty ? 0 : (uint64_t)st.st_ino,
                     (uint64_t)st.st_size, (uint64_t)m.tv_sec, (uint64_t)m.tv_nsec}) {
    h += v + 0x9e3779b97f4a7c15ull;  // splitmix64
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
    h ^= h >> 31;
  }
  return h ? h : 1;
}

// ---------------------------------------------------------------- Scanner

Scanner::~Scanner() {
  Cancel();
  if (started_) pthread_join(thread_, nullptr);
  delete root_;
}

void Scanner::Start(const std::string& path, const std::vector<std::string>& skip) {
  root_path_ = path;
  skip_ = skip;
  started_ = StartThread(&thread_, [](void* p) -> void* { LogThread("scan"); return ThreadMain(p); }, this);
  if (!started_) ThreadMain(this);
}

Node* Scanner::TakeRoot() {
  Node* r = root_;
  root_ = nullptr;
  return r;
}

std::string Scanner::CurrentPath() {
  std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

void* Scanner::ThreadMain(void* p) {
  std::shared_lock walk(ScanIO());
  auto* self = static_cast<Scanner*>(p);
  auto* root = new Node();
  root->name = self->root_path_;
  root->isDir = true;
  struct stat st;
  if (lstat(self->root_path_.c_str(), &st) == 0) {
    root->size = DiskBytes(st);
    root->link = LinkOf(st);  // ScanSync of a file
    root->mtime = (int64_t)st.st_mtime;
    root->stamp = StampOf(st);
    self->Walk(root, self->root_path_, (uint64_t)st.st_dev);
    Log("walk %s: %s, %llu items, %d unreadable; %s", self->root_path_.c_str(),
        self->cancel_ ? "cancelled" : "done", (unsigned long long)self->items_.load(), self->errors_,
        Health().c_str());
  } else {
    root->error = true;
    Log("walk %s: cannot read: %s", self->root_path_.c_str(), strerror(errno));
  }
  self->root_ = root;
  self->done_ = true;
  return nullptr;
}

// The first few unreadable entries of a walk, with why: a failing drive or
// file system shows up here before it takes the console down.
void Scanner::LogWalkError(const char* what, const std::string& path) {
  int e = errno;
  if (++errors_ <= kLoggedErrors)
    Log("walk %s: cannot %s %s: %s%s", root_path_.c_str(), what, path.c_str(), strerror(e),
        errors_ == kLoggedErrors ? " (further errors not logged)" : "");
}

Node* Scanner::ScanSync(const std::string& path) {
  struct stat st;
  if (lstat(path.c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) {
    auto* n = new Node();
    n->name = path;
    n->size = DiskBytes(st);
    n->files = 1;
    n->link = LinkOf(st);
    n->mtime = (int64_t)st.st_mtime;
    n->stamp = StampOf(st);
    return n;
  }
  Scanner s;
  s.root_path_ = path;
  ThreadMain(&s);
  return s.TakeRoot();
}

void Scanner::Walk(Node* dir, const std::string& path, uint64_t dev) {
  DIR* d = opendir(path.c_str());
  if (!d) {
    dir->error = true;
    LogWalkError("open", path);
    return;
  }
  while (!cancel_) {
    errno = 0;
    struct dirent* e = readdir(d);
    if (!e) {
      if (errno) {
        dir->error = true;
        LogWalkError("read directory", path);
      }
      break;
    }
    const char* nm = e->d_name;
    if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;

    std::string child_path = Join(path, nm);
    struct stat st;
    if (lstat(child_path.c_str(), &st) != 0) {
      dir->error = true;
      LogWalkError("stat", child_path);
      continue;
    }
    const uint64_t count = ++items_;
    if ((count & 255) == 0) {
      std::lock_guard<std::mutex> lock(mutex_);
      current_ = child_path;
    }
    if ((count & 63) == 0 && LogDue(&logged_, 2000))
      Log("walk %s: %llu items, at %s", root_path_.c_str(), (unsigned long long)count, child_path.c_str());

    auto* n = new Node();
    n->name = nm;
    n->parent = dir;
    n->mtime = (int64_t)st.st_mtime;
    n->stamp = StampOf(st);
    dir->children.push_back(n);

    if (S_ISDIR(st.st_mode)) {
      n->isDir = true;
      n->size = DiskBytes(st);
      if (std::find(skip_.begin(), skip_.end(), child_path) != skip_.end()) {
        n->isMount = true;  // shown, never descended
      } else if ((uint64_t)st.st_dev != dev) {
        n->isMount = true;  // another volume: has its own entry on the storage list
      } else {
        Walk(n, child_path, dev);
      }
    } else {
      n->files = 1;
      // Count hard-linked data once.
      n->link = LinkOf(st);
      if (n->link) {
        auto key = std::make_pair(n->link->dev, n->link->ino);
        auto it = std::lower_bound(hardlinks_.begin(), hardlinks_.end(), key);
        if (it != hardlinks_.end() && *it == key) {
          n->size = 0;
        } else {
          hardlinks_.insert(it, key);
          n->size = DiskBytes(st);
        }
      } else {
        n->size = DiskBytes(st);
      }
    }
    if (!n->isDir) bytes_ += n->size;
    dir->size += n->size;
    dir->files += n->files;
    dir->mtime = std::max(dir->mtime, n->mtime);
  }
  closedir(d);
  std::sort(dir->children.begin(), dir->children.end(), BySizeDesc);
}

// ---------------------------------------------------------------- Deleter

namespace {

enum class Check { kSame, kChanged, kUnverified };

// Compares `path` (st: its lstat) and everything in it on the same volume with
// `n`, its node: each entry with its own stamp, so one entry's date never hides
// a change in another. kUnverified: part of it could not be read, now or by
// the scan. Holds one pointer per entry of the folders it is in, no paths.
Check CompareInside(const std::string& path, const struct stat& st, const Node* n) {
  if (n->error || !n->stamp) return Check::kUnverified;
  if (StampOf(st) != n->stamp) return Check::kChanged;
  if (!S_ISDIR(st.st_mode)) return Check::kSame;
  std::vector<const Node*> kids(n->children.begin(), n->children.end());
  std::sort(kids.begin(), kids.end(), [](const Node* a, const Node* b) { return a->name < b->name; });
  DIR* d = opendir(path.c_str());
  if (!d) return Check::kUnverified;
  Check result = Check::kSame;
  size_t seen = 0;
  while (result == Check::kSame) {
    errno = 0;
    struct dirent* e = readdir(d);
    if (!e) {
      if (errno) result = Check::kUnverified;
      else if (seen < kids.size()) result = Check::kChanged;  // an entry is gone
      break;
    }
    if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
    seen++;
    auto it = std::lower_bound(kids.begin(), kids.end(), e->d_name,
                               [](const Node* a, const char* name) { return a->name < name; });
    if (it == kids.end() || (*it)->name != e->d_name) {
      result = Check::kChanged;  // added since the scan
      break;
    }
    std::string p = Join(path, e->d_name);
    struct stat cs;
    if (lstat(p.c_str(), &cs) != 0) result = errno == ENOENT ? Check::kChanged : Check::kUnverified;
    // Another volume is never deleted or moved with the folder it is in. One
    // the scan skipped on this volume has contents nobody looked at.
    else if ((*it)->isMount) result = cs.st_dev != st.st_dev ? Check::kSame : Check::kUnverified;
    else result = CompareInside(p, cs, *it);
  }
  closedir(d);
  return result;
}

// Whether `path` is still what the scan saw. Without a node (another volume),
// or for a mounted volume, there is nothing to compare with: kSame. So is a
// path that is gone.
Check CompareWithScan(const std::string& path, const Node* n) {
  struct stat st;
  if (!n || n->isMount) return Check::kSame;
  if (lstat(path.c_str(), &st) != 0) return errno == ENOENT ? Check::kSame : Check::kUnverified;
  return CompareInside(path, st, n);
}

// Why an item was left in place; `done`: "deleted" or "moved".
std::string KeptNote(const std::string& name, Check check, const char* done) {
  return name + (check == Check::kChanged ? " changed since the scan" : " could not be checked completely") +
         ", so it was not " + done + ". Scan again to check it.";
}

// A new scan of an item left in place. One that failed the check stays
// unverified (stamp 0) until the drive is scanned again, as its note says.
Node* Rescan(const std::string& path, Check check) {
  Node* fresh = Scanner::ScanSync(path);
  if (check != Check::kSame) fresh->stamp = 0;
  return fresh;
}

bool Gone(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) != 0 && errno == ENOENT;
}

// The folders of a plan's uninstall that are on the disk before it runs, so
// that afterwards only what the system really removed counts as freed.
class SystemRemoval {
 public:
  explicit SystemRemoval(const DeletePlan& plan) {
    for (size_t i = 0; i < plan.system_sizes.size(); i++)
      if (!Gone(plan.system_removes[i])) there_.push_back({plan.system_removes[i], plan.system_sizes[i]});
  }
  uint64_t Freed() const {
    uint64_t bytes = 0;
    for (const auto& f : there_)
      if (Gone(f.first)) bytes += f.second;
    return bytes;
  }

 private:
  std::vector<std::pair<std::string, uint64_t>> there_;
};

}  // namespace

Deleter::~Deleter() {
  if (started_) pthread_join(thread_, nullptr);
}

void Deleter::Start(const std::vector<Target>& targets, const std::vector<DeletePlan>& plans) {
  for (const Target& t : targets) {
    targets_.push_back(t.node);
    paths_.push_back(t.path);
  }
  plans_ = plans;
  plans_.resize(paths_.size());
  keep_saves_ = !SavesDeletable();
  started_ = StartThread(&thread_, ThreadMain, this);
  if (!started_) ThreadMain(this);
}

std::string Deleter::CurrentPath() {
  std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

void Deleter::SetCurrent(const std::string& text) {
  if (LogDue(&logged_, 2000)) Log("delete: at %s", text.c_str());
  std::lock_guard<std::mutex> lock(mutex_);
  current_ = text;
}

void Deleter::RemovePath(const std::string& path) {
  struct stat st;
  if (lstat(path.c_str(), &st) == 0) Remove(path, (uint64_t)st.st_dev);
}

void* Deleter::ThreadMain(void* p) {
  LogThread("delete");
  auto* self = static_cast<Deleter*>(p);
  std::set<std::string> kept_titles;  // the console refused to uninstall them, or did not finish
  for (size_t i = 0; i < self->paths_.size(); i++) {
    self->index_ = (int)i;
    const std::string& path = self->paths_[i];
    const DeletePlan& plan = self->plans_[i];
    bool keep = false;
    if (!plan.uninstall.empty()) {
      self->touched_.insert(self->touched_.end(), plan.system_removes.begin(), plan.system_removes.end());
      self->touched_.insert(self->touched_.end(), plan.also.begin(), plan.also.end());
      if (kept_titles.count(plan.uninstall)) {
        keep = true;  // asked for another item of this delete: not again
      } else if (TitleListed(plan.uninstall)) {
        // Not listed: another item of this delete uninstalled it, nothing to ask.
        self->SetCurrent("Uninstalling " + plan.uninstall + " through the console");
        SystemRemoval removal(plan);
        std::string why = UninstallTitle(plan.uninstall);
        self->freed_ += removal.Freed();
        if (!why.empty()) {
          // The title stays, so its files do too: deleting them would leave a
          // home screen tile that no longer starts.
          kept_titles.insert(plan.uninstall);
          self->notes_.push_back(why);
          self->errors_++;
          keep = true;
        }
      }
    } else if (!plan.depends_on.empty() && kept_titles.count(plan.depends_on)) {
      Log("delete: %s is still installed, kept %s", plan.depends_on.c_str(), path.c_str());
      keep = true;
    } else if (!plan.uninstall_update.empty()) {
      self->touched_.insert(self->touched_.end(), plan.system_removes.begin(), plan.system_removes.end());
      // Already gone (another item of this delete uninstalled it): nothing to ask.
      if (UpdateListed(plan.uninstall_update)) {
        self->SetCurrent("Uninstalling the update of " + plan.uninstall_update + " through the console");
        SystemRemoval removal(plan);
        std::string why = UninstallUpdate(plan.uninstall_update);
        self->freed_ += removal.Freed();
        if (!why.empty()) {
          // The console still lists the update: deleting its files by hand
          // would leave it a broken one.
          self->notes_.push_back(why);
          self->errors_++;
          keep = true;
        }
      }
    } else if (!plan.addon_title.empty()) {
      self->touched_.insert(self->touched_.end(), plan.system_removes.begin(), plan.system_removes.end());
      SystemRemoval removal(plan);
      bool all = true;
      for (const std::string& label : plan.addon_labels) {
        if (!AddonListed(plan.addon_title, label)) continue;  // another item of this delete took it
        self->SetCurrent("Uninstalling add-on " + label + " of " + plan.addon_title + " through the console");
        std::string why = UninstallAddon(plan.addon_title, label);
        if (!why.empty()) {
          // Left to the console, like an update it still lists.
          self->notes_.push_back(why);
          self->errors_++;
          all = false;
        }
      }
      self->freed_ += removal.Freed();
      keep = !all;
    }
    // Plain files and folders changed since the scan: an upload or install may be writing them.
    Check check = Check::kSame;
    if (!keep && plan.uninstall.empty() && plan.uninstall_update.empty() && plan.addon_title.empty()) {
      check = CompareWithScan(path, self->targets_[i]);
      if (check != Check::kSame) {
        Log("delete: %s, kept %s", check == Check::kChanged ? "changed since the scan" : "not verified", path.c_str());
        self->notes_.push_back(KeptNote(path.substr(path.find_last_of('/') + 1), check, "deleted"));
        keep = true;
      }
    }
    if (!keep) {
      for (const std::string& a : plan.also) self->RemovePath(a);
      self->RemovePath(path);
    }
    bool gone = Gone(path);
    if (gone && !plan.playden_forget.empty() && !AskPlaydenToForget(plan.playden_forget))
      self->notes_.push_back("Playden could not be told about game " + plan.playden_forget +
                             ": uninstall it in Playden too.");
    // Partly deleted: scan what is left here, not while the tree is locked.
    Node* fresh = !gone && self->targets_[i] ? Rescan(path, check) : nullptr;
    self->results_.push_back({self->targets_[i], gone, fresh});
  }
  self->done_ = true;
  return nullptr;
}

// True when something in `path` was kept on purpose: game saves.
bool Deleter::Remove(const std::string& path, uint64_t dev) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0) return false;
  if (keep_saves_ && IsSavePath(path)) {
    Log("delete: kept saves %s", path.c_str());
    saves_kept_++;
    return true;
  }
  SetCurrent(path);
  bool kept = false;
  if (S_ISDIR(st.st_mode)) {
    if ((uint64_t)st.st_dev != dev) {  // never cross into another volume
      errors_++;
      return false;
    }
    if (DIR* d = opendir(path.c_str())) {
      std::vector<std::string> names;
      while (struct dirent* e = readdir(d)) {
        const char* nm = e->d_name;
        if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
        names.push_back(nm);
      }
      closedir(d);
      for (auto& nm : names) kept = Remove(Join(path, nm.c_str()), dev) || kept;
    }
    if (kept) return true;  // what is left in it stays on purpose
    if (rmdir(path.c_str()) == 0) freed_ += DiskBytes(st);
    else errors_++;
  } else if (unlink(path.c_str()) == 0) {
    // A file with other hard links keeps its data until the last one goes:
    // only that unlink gives the space back (lstat above saw the links left).
    if (st.st_nlink <= 1) freed_ += DiskBytes(st);
  } else {
    errors_++;
  }
  return false;
}

// ---------------------------------------------------------------- Mover

static bool RemoveTreeOn(const std::string& path, uint64_t dev) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
  if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0;
  if ((uint64_t)st.st_dev != dev) return false;  // never cross into another volume
  bool ok = true;
  if (DIR* d = opendir(path.c_str())) {
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
      const char* nm = e->d_name;
      if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
      names.push_back(nm);
    }
    closedir(d);
    for (auto& nm : names) ok = RemoveTreeOn(Join(path, nm.c_str()), dev) && ok;
  }
  return rmdir(path.c_str()) == 0 && ok;
}

bool RemoveTree(const std::string& path) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
  return RemoveTreeOn(path, (uint64_t)st.st_dev);
}

Mover::~Mover() {
  if (started_) pthread_join(thread_, nullptr);
}

void Mover::Start(const std::vector<Target>& targets, const std::string& dest, bool scan_dest) {
  targets_ = targets;
  dest_ = dest;
  scan_dest_ = scan_dest;
  started_ = StartThread(&thread_, ThreadMain, this);
  if (!started_) ThreadMain(this);
}

std::string Mover::CurrentPath() {
  std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

void Mover::SetCurrent(const std::string& path) {
  if (LogDue(&logged_, 2000)) Log("move: at %s", path.c_str());
  std::lock_guard<std::mutex> lock(mutex_);
  current_ = path;
}

namespace {

// The access and modification times of `st`, for futimes and utimes: the
// console's libkernel has those, not futimens or utimensat.
void TimesOf(const struct stat& st, struct timeval tv[2]) {
  tv[0] = {st.st_atime, 0};
  tv[1] = {st.st_mtime, 0};
}

// Flushes a folder's entries to the drive. A file system that cannot sync a
// folder this way (EINVAL, ENOTSUP) writes them with its files.
bool SyncDir(const std::string& path) {
  int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY);
  if (fd < 0) return false;
  bool ok = fsync(fd) == 0 || errno == EINVAL || errno == ENOTSUP || errno == EOPNOTSUPP;
  if (!ok) Log("move: fsync %s: %s", path.c_str(), std::strerror(errno));
  close(fd);
  return ok;
}

// The names in a folder. False when it could not be read to its end: readdir
// returns null for an error too, which must not pass for a shorter list.
bool ListNames(const std::string& path, std::vector<std::string>* names) {
  DIR* d = opendir(path.c_str());
  if (!d) return false;
  int error = 0;
  for (;;) {
    errno = 0;
    struct dirent* e = readdir(d);
    if (!e) {
      error = errno;
      break;
    }
    const char* nm = e->d_name;
    if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
    names->push_back(nm);
  }
  closedir(d);
  if (error) Log("move: cannot list %s: %s", path.c_str(), std::strerror(error));
  errno = error;
  return error == 0;
}

bool NodeHasSaves(const Node* n, const std::string& path) {
  for (const Node* c : n->children) {
    if (!c->isDir) continue;
    std::string cp = path + "/" + c->name;
    if (IsSavePath(cp) || NodeHasSaves(c, cp)) return true;
  }
  return false;
}

enum class SaveCheck { Clear, Protected, Unreadable };

SaveCheck CheckDiskSaves(const std::string& path, const struct stat& st) {
  if (!S_ISDIR(st.st_mode)) return SaveCheck::Clear;
  std::vector<std::string> names;
  if (!ListNames(path, &names)) return SaveCheck::Unreadable;
  for (const std::string& nm : names) {
    std::string cp = Join(path, nm.c_str());
    if (IsSavePath(cp)) return SaveCheck::Protected;
    struct stat child;
    if (lstat(cp.c_str(), &child) != 0) return SaveCheck::Unreadable;
    if (child.st_dev != st.st_dev || !S_ISDIR(child.st_mode)) continue;
    SaveCheck result = CheckDiskSaves(cp, child);
    if (result != SaveCheck::Clear) return result;
  }
  return SaveCheck::Clear;
}

int64_t Nanoseconds(const struct timespec& t) { return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec; }

}  // namespace

std::string MoveSaveWarning(const PathTarget& t) {
  if (t.node) {
    if (!NodeHasSaves(t.node, t.path)) return "";
  } else {
    // A cut item outside the scan needs its own walk, with no count or raw label read.
    std::unique_lock walk(ScanIO());
    struct stat st;
    SaveCheck result = lstat(t.path.c_str(), &st) == 0 ? CheckDiskSaves(t.path, st) : SaveCheck::Unreadable;
    if (result == SaveCheck::Clear) return "";
    if (result == SaveCheck::Unreadable)
      return KeptNote(t.path.substr(t.path.find_last_of('/') + 1), Check::kUnverified, "moved");
  }
  return "Game saves are protected, and this folder holds some. To move it, turn off Protect Game Saves in Settings";
}

Mover::Stamp::Stamp(const struct stat& st)
    : dev((uint64_t)st.st_dev), ino((uint64_t)st.st_ino), size((uint64_t)st.st_size), mode((uint32_t)st.st_mode),
      links((uint64_t)st.st_nlink) {
#if defined(__APPLE__)
  mtime = Nanoseconds(st.st_mtimespec);
  ctime = Nanoseconds(st.st_ctimespec);
#else
  mtime = Nanoseconds(st.st_mtim);
  ctime = Nanoseconds(st.st_ctim);
#endif
}

bool Mover::Stamp::SameEntry(const Stamp& o) const {
  // As in StampOf: an empty file has no lasting number on exFAT.
  bool empty = S_ISREG(mode) && size == 0 && o.size == 0;
  return dev == o.dev && (ino == o.ino || empty) && (mode & S_IFMT) == (o.mode & S_IFMT);
}

bool Mover::Stamp::Unchanged(const Stamp& o) const {
  return SameEntry(o) && size == o.size && mtime == o.mtime && ctime == o.ctime;
}

// True when what is at the entry's destination is what the copy made there. The
// date may differ by 2 seconds: exFAT rounds it when it writes it to the drive.
bool Mover::OwnsCopy(const Copied& c) {
  struct stat st;
  if (!c.made || lstat(c.dst.c_str(), &st) != 0) return false;
  Stamp now(st);
  if (!now.SameEntry(c.copy)) return false;
  return S_ISDIR(st.st_mode) || (now.size == c.copy.size && std::llabs(now.mtime - c.copy.mtime) <= 2000000000);
}

// After the copy, before anything is removed: true when every entry is still
// what was copied, with nothing added, and its copy is still there.
bool Mover::Verify(const std::vector<Copied>& copied) {
  for (const Copied& c : copied) {
    if (cancel_) return false;
    struct stat st;
    if (lstat(c.src.c_str(), &st) != 0 || !Stamp(st).Unchanged(c.source)) {
      Log("move: changed while it was copied: %s", c.src.c_str());
      changed_ = true;
      return false;
    }
    if (!OwnsCopy(c)) {
      Log("move: the copy changed or is gone: %s", c.dst.c_str());
      return false;
    }
    if (!S_ISDIR(st.st_mode)) continue;
    // Some file systems (FAT) leave a folder's date alone when an entry is added.
    std::vector<std::string> names;
    if (!ListNames(c.src, &names)) return false;
    if (names.size() != c.children) {
      Log("move: entries added or removed while it was copied: %s", c.src.c_str());
      changed_ = true;
      return false;
    }
  }
  return true;
}

// Removes the originals of a verified copy, contents before their folder, each
// checked again first. Folders only go once empty (rmdir), so what was added
// since stays. What stays is named in the notes.
void Mover::RemoveOriginals(const std::vector<Copied>& copied) {
  const size_t kNamed = 20;  // notes per moved item: a read-only drive keeps them all
  std::set<std::string> left;
  size_t kept = 0;
  bool failed = false;
  auto keep = [&](const std::string& path, const char* why) {
    left.insert(path);
    if (++kept > kNamed) return;
    Log("move: kept: %s%s", path.c_str(), why);
    notes_.push_back(path + why);
  };
  const char* kChanged = " changed or was added during the move, so it was kept in its old place.";
  const char* kFailed = " was copied but could not be removed from its old place.";
  for (size_t i = copied.size(); i-- > 0;) {
    const Copied& c = copied[i];
    struct stat st;
    if (lstat(c.src.c_str(), &st) != 0) {
      if (errno == ENOENT) continue;  // removed by something else
      failed = true;
      keep(c.src, kFailed);
      continue;
    }
    Stamp now(st);
    if (S_ISDIR(c.source.mode)) {
      // Its dates changed as its contents went: only what it is counts.
      if (!now.SameEntry(c.source) || !OwnsCopy(c)) {
        keep(c.src, kChanged);
        continue;
      }
      if (rmdir(c.src.c_str()) == 0) continue;
      int error = errno;
      std::vector<std::string> names;
      if ((error != ENOTEMPTY && error != EEXIST) || !ListNames(c.src, &names) || names.empty()) {
        failed = true;
        keep(c.src, kFailed);
        continue;
      }
      for (const std::string& nm : names) {
        std::string p = Join(c.src, nm.c_str());
        if (!left.count(p)) keep(p, kChanged);
      }
      left.insert(c.src);
      continue;
    }
    // Removing one hard link sets the change time of the others.
    if (c.source.links > 1) now.ctime = c.source.ctime;
    if (!now.Unchanged(c.source) || !OwnsCopy(c)) {
      keep(c.src, kChanged);
    } else if (unlink(c.src.c_str()) != 0 && errno != ENOENT) {
      failed = true;
      keep(c.src, kFailed);
    }
  }
  if (kept > kNamed) notes_.push_back("More items in " + copied[0].src + " were kept in their old place.");
  if (failed) errors_++;
}

// Removes what a copy made at its destination, and nothing else: an entry
// something else put there, or changed since, stays. True when something did.
bool Mover::RemoveCopy(const std::vector<Copied>& copied) {
  bool left = false;
  for (size_t i = copied.size(); i-- > 0;) {
    const Copied& c = copied[i];
    struct stat st;
    if (!c.made || (lstat(c.dst.c_str(), &st) != 0 && errno == ENOENT)) continue;
    if (OwnsCopy(c) && (S_ISDIR(c.copy.mode) ? rmdir(c.dst.c_str()) : unlink(c.dst.c_str())) == 0) continue;
    Log("move: left at the destination: %s", c.dst.c_str());
    left = true;
  }
  if (left) notes_.push_back("Part of the unfinished copy was left at " + copied[0].dst + ".");
  return left;
}

void* Mover::ThreadMain(void* p) {
  LogThread("move");
  auto* self = static_cast<Mover*>(p);
  for (size_t i = 0; i < self->targets_.size(); i++) {
    self->index_ = (int)i;
    const Target& t = self->targets_[i];
    if (self->cancel_) {  // left where it is, as scanned
      self->stopped_ = true;
      self->results_.push_back({t.node, false, nullptr});
      continue;
    }
    self->SetCurrent(t.path);
    size_t slash = t.path.find_last_of('/');
    std::string name = slash == std::string::npos ? t.path : t.path.substr(slash + 1);
    std::string dst = Join(self->dest_, name.c_str());
    Check check = Check::kSame;
    auto changed = [&]() {
      check = CompareWithScan(t.path, t.node);
      return check != Check::kSame;
    };
    auto note_changed = [&]() {
      Log("move: %s, kept %s", check == Check::kChanged ? "changed since the scan" : "not verified", t.path.c_str());
      self->notes_.push_back(KeptNote(name, check, "moved"));
    };
    bool renamed = false, copied = false;
    uint64_t stamp = 0;
    struct stat st;
    if (lstat(dst.c_str(), &st) == 0) {  // never overwrite
      Log("move: %s already exists", dst.c_str());
      self->errors_++;
    } else if (changed()) {
      // An upload or install may be writing it.
      note_changed();
    } else if (self->cancel_) {  // while its dates were checked
      self->stopped_ = true;
      self->results_.push_back({t.node, false, nullptr});
      continue;
    } else if (rename(t.path.c_str(), dst.c_str()) == 0) {
      renamed = true;
      // Checked just above; moving it may change its own number or date.
      if (lstat(dst.c_str(), &st) == 0) stamp = StampOf(st);
      self->moved_ += t.size;
    } else if (errno == EXDEV && lstat(t.path.c_str(), &st) == 0) {
      // Another volume: copy all of it to the drive, then remove the original.
      uint64_t before = self->moved_;
      std::vector<Copied> entries;
      self->changed_ = false;
      if (self->Copy(t.path, dst, (uint64_t)st.st_dev, &entries) && SyncDir(self->dest_) && self->Verify(entries)) {
        copied = true;
        self->RemoveOriginals(entries);
      } else {
        bool cancelled = self->cancel_;
        if (cancelled) self->stopped_ = true;
        Log("move: copy of %s %s, removing the partial copy", t.path.c_str(),
            self->changed_ ? "changed meanwhile" : cancelled ? "cancelled" : "failed");
        copied = self->RemoveCopy(entries);  // what stays there is scanned below
        self->moved_ = before;
        if (self->changed_) {
          check = Check::kChanged;
          self->notes_.push_back(name + " changed while it was copied, so it was not moved. Scan again to check it.");
        } else if (!cancelled) {
          self->notes_.push_back(name + " could not be copied completely, so it was not moved.");
          self->errors_++;
        }
      }
    } else {
      Log("move: %s: %s", t.path.c_str(), std::strerror(errno));
      self->errors_++;
    }
    bool gone = lstat(t.path.c_str(), &st) != 0 && errno == ENOENT;
    // Left in place or partly moved: scan what is left here, not while the tree is locked.
    Node* fresh = !gone && t.node ? Rescan(t.path, check) : nullptr;
    Node* arrived = nullptr;
    if (self->scan_dest_ && (copied || (renamed && !t.node))) {
      arrived = Scanner::ScanSync(dst);
      arrived->name = name;  // a child of the destination, not a root
    }
    self->results_.push_back({t.node, gone, fresh, renamed, arrived, stamp});
  }
  self->done_ = true;
  return nullptr;
}

// Copies `src` to `dst` with its dates, each file and folder flushed to the
// drive, and adds every entry to `copied`, a folder before its contents. False
// when anything failed or changed meanwhile (changed_), or Cancel() was called.
bool Mover::Copy(const std::string& src, const std::string& dst, uint64_t dev, std::vector<Copied>* copied) {
  if (cancel_) return false;
  struct stat st;
  if (lstat(src.c_str(), &st) != 0) {
    changed_ = errno == ENOENT;  // listed a moment ago
    return false;
  }
  SetCurrent(src);
  size_t at = copied->size();
  copied->push_back({src, dst, Stamp(st)});
  // Notes what was made at `dst`, so that a rollback removes only that.
  auto made = [&]() {
    struct stat ds;
    if (lstat(dst.c_str(), &ds) != 0) return false;
    (*copied)[at].copy = Stamp(ds);
    (*copied)[at].made = true;
    return true;
  };
  struct timeval times[2];
  TimesOf(st, times);
  if (S_ISDIR(st.st_mode)) {
    if ((uint64_t)st.st_dev != dev) return false;  // a volume mounted inside
    if (mkdir(dst.c_str(), (st.st_mode & 07777) | 0700) != 0 || !made()) return false;
    std::vector<std::string> names;
    if (!ListNames(src, &names)) return false;
    (*copied)[at].children = names.size();
    for (auto& nm : names)
      if (!Copy(Join(src, nm.c_str()), Join(dst, nm.c_str()), dev, copied)) return false;
    // Last: adding the entries above set the folder's date to now.
    if (utimes(dst.c_str(), times) != 0)
      Log("move: dates of %s: %s", dst.c_str(), std::strerror(errno));
    return SyncDir(dst);
  }
  if (S_ISLNK(st.st_mode)) {
    char buf[4096];
    ssize_t n = readlink(src.c_str(), buf, sizeof buf - 1);
    if (n < 0) return false;
    buf[n] = 0;
    // Dated now: lutimes is not in the console's libkernel, and an unknown
    // system call would stop the app.
    return symlink(buf, dst.c_str()) == 0 && made();  // its folder's sync writes it
  }
  if (!S_ISREG(st.st_mode)) return false;
  return CopyFile(st, &(*copied)[at]);
}

bool Mover::CopyFile(const struct stat& st, Copied* entry) {
  const std::string &src = entry->src, &dst = entry->dst;
  int in = open(src.c_str(), O_RDONLY | O_NOFOLLOW);
  if (in < 0) return false;
  struct stat is;
  if (fstat(in, &is) != 0 || !Stamp(is).Unchanged(entry->source)) {
    changed_ = true;
    close(in);
    return false;
  }
  int out = open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL, (st.st_mode & 07777) | 0600);
  if (out < 0) {
    close(in);
    return false;
  }
  // Flushed every so often too, not only at the end: the progress then shows
  // what is on the drive, and a big file's last flush does not take minutes.
  const uint64_t kSyncEvery = 128ull << 20;
  uint64_t unsynced = 0, total = 0;
  std::vector<char> buf(1 << 20);
  bool ok = true;
  while (ok) {
    if (cancel_) {
      ok = false;
      break;
    }
    ssize_t n = read(in, buf.data(), buf.size());
    if (n == 0) break;
    if (n < 0) {
      if (errno == EINTR) continue;
      ok = false;
      break;
    }
    for (ssize_t off = 0; off < n;) {
      ssize_t w = write(out, buf.data() + off, (size_t)(n - off));
      if (w < 0) {
        if (errno == EINTR) continue;
        ok = false;
        break;
      }
      off += w;
      moved_ += (uint64_t)w;
    }
    unsynced += (uint64_t)n;
    total += (uint64_t)n;
    if (ok && unsynced >= kSyncEvery) {
      if (fsync(out) != 0) ok = false;
      unsynced = 0;
    }
  }
  if (ok) {
    if (fstat(in, &is) != 0) {
      ok = false;
    } else if (!Stamp(is).Unchanged(entry->source)) {
      changed_ = true;
      ok = false;
    } else if (total != entry->source.size) {
      Log("move: read %llu of %llu bytes of %s", (unsigned long long)total,
          (unsigned long long)entry->source.size, src.c_str());
      ok = false;
    }
  }
  close(in);
  if (ok) {
    struct timeval times[2];
    TimesOf(st, times);
    if (futimes(out, times) != 0) Log("move: dates of %s: %s", dst.c_str(), std::strerror(errno));
    if (fsync(out) != 0) {
      Log("move: fsync %s: %s", dst.c_str(), std::strerror(errno));
      ok = false;
    }
  }
  // Even of a failed copy: it is this one to remove. Taken now, as exFAT
  // numbers a file by its first block, which an empty file does not have.
  struct stat os;
  if (fstat(out, &os) == 0) {
    entry->copy = Stamp(os);
    entry->made = true;
  } else {
    ok = false;
  }
  if (close(out) != 0) ok = false;
  return ok;
}

// ---------------------------------------------------------------- queries

std::vector<Node*> BiggestFiles(Node* root, size_t limit, const FileKeep& keep, const DirMark& mark) {
  auto cmp = [](const Node* a, const Node* b) { return a->size > b->size; };
  std::priority_queue<Node*, std::vector<Node*>, decltype(cmp)> heap(cmp);
  std::vector<std::pair<Node*, bool>> stack{{root, mark && mark(root)}};
  while (!stack.empty()) {
    auto [n, marked] = stack.back();
    stack.pop_back();
    if (n->isDir) {
      for (Node* c : n->children) stack.emplace_back(c, marked || (mark && c->isDir && mark(c)));
    } else if (n->size > 0 && (!keep || keep(n, marked))) {
      if (heap.size() < limit) heap.push(n);
      else if (n->size > heap.top()->size) {
        heap.pop();
        heap.push(n);
      }
    }
  }
  std::vector<Node*> out;
  while (!heap.empty()) {
    out.push_back(heap.top());
    heap.pop();
  }
  std::reverse(out.begin(), out.end());
  return out;
}
