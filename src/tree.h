// SPDX-License-Identifier: GPL-3.0-or-later
// File tree model, background scanner, deleter and mover.
#pragma once

#include <pthread.h>
#include <sys/stat.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "uninstall.h"

// Which file on disk a hard-linked name belongs to. Only one of its names in a
// tree has the file's bytes as its size, the others have 0.
struct HardLink {
  uint64_t dev, ino;
  uint64_t bytes;  // on disk
};

struct Node {
  std::string name;              // root: full path; others: entry name
  Node* parent = nullptr;
  std::vector<Node*> children;   // sorted by size, biggest first
  uint64_t size = 0;             // bytes on disk, including all descendants
  uint64_t files = 0;            // regular files (and links) inside, incl. self
  int64_t mtime = 0;             // newest modification time inside, incl. self (Unix seconds)
  uint64_t stamp = 0;            // the entry itself as scanned (StampOf in tree.cpp); 0: not known
  uint32_t id = 0;               // its number in the Index; never reused by a later scan of the same run
  std::unique_ptr<HardLink> link;  // only for a file with other hard links
  bool isDir = false;
  bool isMount = false;          // another volume mounted here; not descended
  bool error = false;            // could not be read completely

  ~Node();
  std::string path() const;
  bool isAncestorOf(const Node* n) const;  // true also when n == this
};

// id -> node, so the web UI can refer to nodes by number. Ids keep counting
// up across Clear(), so an id the page still holds from an earlier scan finds
// nothing instead of whatever now has the same number. They start over when the
// app restarts: requests that change files also name the scan (/api/status "scan").
class Index {
 public:
  void Add(Node* subtree);
  void Remove(Node* subtree);  // before freeing it
  Node* Get(uint32_t id) const { return id >= base_ && id - base_ < v_.size() ? v_[id - base_] : nullptr; }
  void Clear() {
    base_ += (uint32_t)v_.size();
    v_.clear();
  }

 private:
  uint32_t base_ = 0;  // id of v_[0]
  std::vector<Node*> v_;
};

// Take a node out of the tree, subtracting its size from its ancestors and
// keeping sibling lists sorted. The caller owns it then.
void Detach(Node* n);

// Put a node that is in no tree into the folder `dir`, adding its size to the
// folder and its ancestors and keeping sibling lists sorted.
void Attach(Node* n, Node* dir);

// Remove a node from the tree, subtracting its size from its ancestors and
// keeping sibling lists sorted. Frees the node.
void DetachAndFree(Node* n);

// Re-sort `n` inside its parent and up the chain after sizes changed.
void ResortUp(Node* n);

// Count each hard-linked file once again after names were removed from the tree
// or parts of it were scanned anew: a file whose counted name is gone is counted
// at one that is left, and one counted at several names keeps only one of them.
// Fixes the sizes and order of the folders above.
void RecountHardLinks(Node* root);

// A scan that runs on its own thread. Poll Done(), then take the root.
class Scanner {
 public:
  ~Scanner();
  void Start(const std::string& path, const std::vector<std::string>& skip);
  void Cancel() { cancel_ = true; }
  bool Done() const { return done_.load(); }
  bool Cancelled() const { return cancel_.load(); }
  Node* TakeRoot();  // caller owns; valid once Done()

  uint64_t Items() const { return items_.load(); }
  uint64_t Bytes() const { return bytes_.load(); }
  std::string CurrentPath();

  // Synchronous scan of a file or folder, used to refresh a subtree after a
  // partial delete, and for items that arrived from outside the scanned tree.
  static Node* ScanSync(const std::string& path);

 private:
  static void* ThreadMain(void* self);
  void Walk(Node* dir, const std::string& path, uint64_t dev);
  void LogWalkError(const char* what, const std::string& path);
  static constexpr int kLoggedErrors = 20;
  int errors_ = 0;

  pthread_t thread_{};
  bool started_ = false;
  std::mutex mutex_;
  std::string root_path_;
  std::string current_;
  std::vector<std::string> skip_;
  Node* root_ = nullptr;
  std::atomic<bool> done_{false};
  std::atomic<bool> cancel_{false};
  std::atomic<uint64_t> items_{0};
  std::atomic<uint64_t> bytes_{0};
  std::vector<std::pair<uint64_t, uint64_t>> hardlinks_;  // (dev, ino), sorted
  long long logged_ = 0;  // LogDue
};

// A selected file or folder to delete or move.
struct PathTarget {
  std::string path;
  Node* node;         // its node in the scanned tree, or null (another volume)
  uint64_t size = 0;  // bytes on disk, for progress
};

// Deletes a list of paths on its own thread. Only reads the tree, which must
// not change until it is done. A path
// whose plan names a title (or a title's update or add-ons) has it uninstalled
// through the system first, and is left alone when that fails. Unless saves
// may be deleted (SavesDeletable() as it starts), every save folder is kept,
// even inside a selected folder. A file or folder where anything differs from
// the scan (an entry's identity, size or modification time, an entry added or
// gone), or that could not be read completely, is left alone, with a note:
// something, an upload or an install, may be using it.
class Deleter {
 public:
  using Target = PathTarget;
  struct Result {
    Node* node;
    bool gone;              // path no longer exists
    Node* fresh = nullptr;  // a new scan of it when node is set and it is not gone; caller owns
  };
  ~Deleter();
  // plans: one per target (PlanDelete's), or none for plain deletes.
  void Start(const std::vector<Target>& targets, const std::vector<DeletePlan>& plans = {});
  bool Done() const { return done_.load(); }
  int Index() const { return index_.load(); }
  size_t Total() const { return paths_.size(); }
  uint64_t Freed() const { return freed_.load(); }
  uint64_t Errors() const { return errors_.load(); }
  std::string CurrentPath();
  const std::vector<Result>& Results() const { return results_; }
  // Valid once Done(): what went wrong in words, and other paths that may be
  // gone now (what the uninstalls removed).
  const std::vector<std::string>& Notes() const { return notes_; }
  const std::vector<std::string>& Touched() const { return touched_; }
  uint64_t SavesKept() const { return saves_kept_.load(); }  // save folders left in place

 private:
  static void* ThreadMain(void* self);
  bool Remove(const std::string& path, uint64_t dev);
  void RemovePath(const std::string& path);
  void SetCurrent(const std::string& text);
  long long logged_ = 0;  // LogDue

  pthread_t thread_{};
  bool started_ = false;
  std::mutex mutex_;
  std::vector<Node*> targets_;
  std::vector<std::string> paths_;
  std::vector<DeletePlan> plans_;
  std::vector<Result> results_;
  std::vector<std::string> notes_, touched_;
  std::string current_;
  std::atomic<bool> done_{false};
  std::atomic<int> index_{0};
  std::atomic<uint64_t> freed_{0};
  std::atomic<uint64_t> errors_{0};
  std::atomic<uint64_t> saves_kept_{0};
  bool keep_saves_ = true;
};

// Why save protection forbids the move, or empty when the check passed.
std::string MoveSaveWarning(const PathTarget& t);

// Moves a list of paths into a folder on its own thread. Only reads the tree,
// which must not change until it is done.
// Within a volume an item is renamed; to another volume it is copied with its
// dates, flushed to the drive (fsync), and the original is removed only once
// the whole copy succeeded and nothing in it changed meanwhile: exactly the
// entries copied, each checked again, so what is added later stays. An item
// whose name already exists in the folder is left alone, and so is one changed
// since the scan (as Deleter does), or written while it was being copied.
// Cancel() stops the copy in progress: its partial copy is removed (never what
// something else put there), and it and the items after it stay where they are.
// An item whose originals are already being removed is finished.
// A renamed item keeps its scan: only an item without one, or a copy, is
// scanned where it arrived, and the rest of the folder never is.
class Mover {
 public:
  using Target = PathTarget;
  struct Result {
    Node* node;
    bool gone;              // source path no longer exists
    Node* fresh = nullptr;  // a new scan of it when node is set and it may have changed; caller owns
    bool renamed = false;   // moved within its volume: node is still right, below the destination
    Node* arrived = nullptr;  // a scan of it at the destination (scan_dest, not renamed or no node); caller owns
    uint64_t stamp = 0;       // renamed: its Node::stamp at the destination
  };
  ~Mover();
  // scan_dest: the destination is in the scanned tree, so scan what arrives
  // there without a node to move.
  void Start(const std::vector<Target>& targets, const std::string& dest, bool scan_dest);
  bool Done() const { return done_.load(); }
  int Index() const { return index_.load(); }
  size_t Total() const { return targets_.size(); }
  uint64_t Moved() const { return moved_.load(); }
  uint64_t Errors() const { return errors_.load(); }
  std::string CurrentPath();
  const std::vector<Result>& Results() const { return results_; }
  void Cancel() { cancel_ = true; }
  bool Cancelling() const { return cancel_.load(); }
  // Valid once Done(): true when Cancel() left an item where it was. False when
  // it came too late to stop anything.
  bool Cancelled() const { return stopped_; }
  // Valid once Done(): what was left in place and why, in words.
  const std::vector<std::string>& Notes() const { return notes_; }

 private:
  static void* ThreadMain(void* self);
  // What tells whether an entry is still the same one, unchanged.
  struct Stamp {
    Stamp() = default;
    explicit Stamp(const struct stat& st);
    bool SameEntry(const Stamp& o) const;
    bool Unchanged(const Stamp& o) const;
    uint64_t dev = 0, ino = 0, size = 0;
    uint32_t mode = 0;
    uint64_t links = 0;
    int64_t mtime = 0, ctime = 0;  // nanoseconds
  };
  // An entry copied to another volume.
  struct Copied {
    std::string src, dst;
    Stamp source;         // the original, as it was copied
    Stamp copy = {};      // what was made at dst, when `made`
    bool made = false;
    size_t children = 0;  // entries in a folder
  };
  bool Copy(const std::string& src, const std::string& dst, uint64_t dev, std::vector<Copied>* copied);
  bool CopyFile(const struct stat& st, Copied* entry);
  bool Verify(const std::vector<Copied>& copied);
  void RemoveOriginals(const std::vector<Copied>& copied);
  bool RemoveCopy(const std::vector<Copied>& copied);
  static bool OwnsCopy(const Copied& c);
  void SetCurrent(const std::string& path);
  long long logged_ = 0;  // LogDue

  pthread_t thread_{};
  bool started_ = false;
  std::mutex mutex_;
  std::vector<Target> targets_;
  std::string dest_;
  bool scan_dest_ = false;
  bool changed_ = false;  // the item being copied was written meanwhile
  bool stopped_ = false;  // Cancel() kept an item from moving
  std::vector<Result> results_;
  std::vector<std::string> notes_;
  std::string current_;
  std::atomic<bool> done_{false};
  std::atomic<bool> cancel_{false};
  std::atomic<int> index_{0};
  std::atomic<uint64_t> moved_{0};
  std::atomic<uint64_t> errors_{0};
};

// Removes a file or folder tree, staying on its volume. True when it is gone.
bool RemoveTree(const std::string& path);

// The biggest regular files below `root`. With `keep`, only the files it keeps:
// `marked` tells whether the file is below a folder `mark` returned true for.
using FileKeep = std::function<bool(const Node* file, bool marked)>;
using DirMark = std::function<bool(const Node* dir)>;
std::vector<Node*> BiggestFiles(Node* root, size_t limit, const FileKeep& keep = {},
                                const DirMark& mark = {});
