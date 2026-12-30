// SPDX-License-Identifier: GPL-3.0-or-later
// A move to another drive (Mover, src/tree.cpp): it removes exactly what it
// copied. Entries added or changed meanwhile, failed reads and a cancel keep the
// originals, and undoing a copy never removes what something else put there.
//
//   c++ -std=c++23 -Wall -Wextra -Isrc tests/review_cross_drive_test.cpp -o build/review_cross_drive_test -pthread
//   build/review_cross_drive_test [a folder on another drive]
//
// Without a folder both sides are in one temporary folder, and rename() is made
// to fail as it does between two drives. TMPDIR on another drive makes that one
// the source (exFAT to exFAT fails on a Mac, which adds "._" files by itself).
// tree.cpp is compiled in here, with the system calls below replaced, so that
// each change comes at an exact moment.
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>

#include "platform.h"
#include "system.h"
#include "tree.h"

namespace fs = std::filesystem;

// Each runs before the real call; a set errno makes the call fail with it.
static std::function<void(const std::string& src, const std::string& dst)> on_rename;
static std::function<void(int fd)> on_read;
static std::function<void(const std::string& path)> on_unlink;
static std::function<bool(const char* name)> on_readdir;  // true: the listing fails here
static bool short_read = false;
static bool cross = true;

static int TestRename(const char* a, const char* b) {
  if (on_rename) on_rename(a, b);
  if (!cross) return rename(a, b);
  errno = EXDEV;
  return -1;
}
static ssize_t TestRead(int fd, void* buf, size_t n) {
  errno = 0;
  if (on_read) on_read(fd);
  if (errno) return -1;
  return short_read ? 0 : read(fd, buf, n);
}
static int TestUnlink(const char* path) {
  if (on_unlink) on_unlink(path);
  return unlink(path);
}
static struct dirent* TestReaddir(DIR* d) {
  struct dirent* e = readdir(d);
  if (e && on_readdir && on_readdir(e->d_name)) {
    errno = EIO;
    return nullptr;
  }
  return e;
}

#define rename(a, b) TestRename(a, b)
#define read(fd, buf, n) TestRead(fd, buf, n)
#define unlink(p) TestUnlink(p)
#define readdir(d) TestReaddir(d)
#include "../src/tree.cpp"
#undef rename
#undef read
#undef unlink
#undef readdir

// What tree.cpp needs from the rest of the app.
static bool verbose = std::getenv("VERBOSE") != nullptr;
void Log(const char* fmt, ...) {
  if (!verbose) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
  std::fputc('\n', stderr);
}
void LogThread(const char*) {}
static int progress_checks = 0;
bool LogDue(long long*, int) { ++progress_checks; return false; }
std::string Health() { return ""; }
uint64_t DiskBytes(const struct stat& st) { return (uint64_t)st.st_blocks * 512; }
bool IsSavePath(const std::string&) { return false; }
bool SavesDeletable() { return true; }
bool TitleListed(const std::string&) { return false; }
std::string UninstallTitle(const std::string&) { return ""; }
bool UpdateListed(const std::string&) { return false; }
std::string UninstallUpdate(const std::string&) { return ""; }
bool AddonListed(const std::string&, const std::string&) { return false; }
std::string UninstallAddon(const std::string&, const std::string&) { return ""; }
bool AskPlaydenToForget(const std::string&) { return true; }

static int failed = 0;
static void CheckMove(const std::string& name, bool ok, const std::string& detail = "") {
  std::printf("%s%s%s\n", ok ? "ok   " : "FAIL ", name.c_str(), ok ? "" : (" -- " + detail).c_str());
  failed += !ok;
}

static void Write(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
static std::string Text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

static fs::path g_src, g_dst;
static const std::string kBig(3 << 20, 'b');

// The folder every case moves: src/item/{a.bin, sub/b.bin, sub/c.txt, empty.txt, empty/}.
static void Reset() {
  on_rename = nullptr;
  on_read = nullptr;
  on_unlink = nullptr;
  on_readdir = nullptr;
  short_read = false;
  cross = true;
  fs::remove_all(g_src);
  fs::remove_all(g_dst);
  fs::create_directories(g_src / "item/sub");
  fs::create_directories(g_src / "item/empty");
  fs::create_directories(g_dst);
  Write(g_src / "item/a.bin", kBig);
  Write(g_src / "item/sub/b.bin", kBig);
  Write(g_src / "item/sub/c.txt", "hello");
  Write(g_src / "item/empty.txt", "");
}

struct Outcome {
  bool gone = false, cancelled = false;
  uint64_t errors = 0, moved = 0;
  std::string notes;
};
// As a paste from another storage: no node of the source in the scanned tree.
static Mover* g_mover;
static Outcome Move() {
  Mover m;
  g_mover = &m;
  m.Start({{(g_src / "item").string(), nullptr, 1}}, g_dst.string(), false);
  while (!m.Done()) usleep(1000);
  Outcome o{m.Results()[0].gone, m.Cancelled(), m.Errors(), m.Moved(), ""};
  for (const std::string& n : m.Notes()) o.notes += n + "\n";
  return o;
}
static std::string Say(const Outcome& o) {
  return "gone " + std::to_string(o.gone) + ", errors " + std::to_string(o.errors) + ", moved " +
         std::to_string(o.moved) + ", notes: " + o.notes;
}
static bool Has(const Outcome& o, const std::string& s) { return o.notes.find(s) != std::string::npos; }
static bool SourceWhole() {
  return Text(g_src / "item/a.bin").size() == kBig.size() && Text(g_src / "item/sub/b.bin").size() == kBig.size() &&
         fs::exists(g_src / "item/sub/c.txt") && fs::exists(g_src / "item/empty");
}
// Everything kept in its place, no copy left behind.
static void CheckKept(const std::string& name, const Outcome& o, const std::string& note, uint64_t errors) {
  CheckMove(name, !o.gone && SourceWhole() && !fs::exists(g_dst / "item") && o.moved == 0 && o.errors == errors &&
                  (note.empty() ? o.notes.empty() : Has(o, note)), Say(o));
}
// Runs `f` once, at the `n`th read.
static void AtRead(int n, std::function<void()> f) {
  on_read = [=](int) mutable {
    if (--n == 0) {
      f();
      errno = 0;
    }
  };
}

int main(int argc, char** argv) {
  std::string tmpl = (fs::temp_directory_path() / "dsa-cross-drive-XXXXXX").string();
  if (!mkdtemp(tmpl.data())) return 1;
  g_src = fs::path(tmpl) / "src";
  g_dst = argc > 1 ? fs::path(argv[1]) / "dsa-cross-drive-test" : fs::path(tmpl) / "dst";
  if (argc > 1 && fs::exists(g_dst)) {
    std::printf("%s is in the way\n", g_dst.c_str());
    return 1;
  }
  const std::string kChanged = "item changed while it was copied";
  const std::string kIncomplete = "item could not be copied completely";
  const std::string kLeft = "Part of the unfinished copy was left at";

  Reset();
  for (int i = 0; i < 32; ++i) {
    auto folder = g_src / "small" / std::to_string(i);
    fs::create_directories(folder);
    Write(folder / "entry", "x");
  }
  delete Scanner::ScanSync((g_src / "small").string());
  CheckMove("scan checks progress across small folders", progress_checks == 1);
  on_readdir = [](const char* n) { return !std::strcmp(n, "a.bin"); };
  Node* partial = Scanner::ScanSync((g_src / "item").string());
  CheckMove("a directory read failure marks the scan incomplete", partial && partial->error);
  delete partial;

  // A cut folder outside the current scan needs one save check on disk.
  PathTarget cut{(g_src / "item").string(), nullptr, 0};
  int visits = 0;
  bool blocked = false;
  on_readdir = [&](const char* n) {
    if (!std::strcmp(n, "b.bin")) {
      ++visits;
      std::thread probe([&] {
        bool can_read = TryLabelRead().owns_lock();
        std::shared_lock count(ScanIO(), std::try_to_lock);
        blocked = !can_read && !count;
      });
      probe.join();
    }
    return false;
  };
  CheckMove("a cut folder is checked once without a concurrent count or raw label read",
            MoveSaveWarning(cut).empty() && visits == 1 && blocked && TryLabelRead());
  on_readdir = [](const char* n) { return !std::strcmp(n, "b.bin"); };
  CheckMove("a partial directory listing blocks the move",
            MoveSaveWarning(cut).find("could not be checked completely") != std::string::npos);

  Reset();
  fs::create_symlink("c.txt", g_src / "item/sub/link");
  std::error_code no_links;  // exFAT has no hard links
  fs::create_hard_link(g_src / "item/sub/c.txt", g_src / "item/hard.txt", no_links);
  Outcome o = Move();
  CheckMove("an unchanged folder moves whole, links included",
        o.gone && !o.errors && o.notes.empty() && Text(g_dst / "item/a.bin") == kBig &&
            Text(g_dst / "item/sub/b.bin") == kBig && (no_links || Text(g_dst / "item/hard.txt") == "hello") &&
            fs::is_symlink(fs::symlink_status(g_dst / "item/sub/link")) && fs::is_directory(g_dst / "item/empty") &&
            fs::exists(g_dst / "item/empty.txt"),
        Say(o));

  // ---- late additions
  Reset();
  AtRead(2, [] { Write(g_src / "item/late.txt", "late"); });
  o = Move();
  CheckKept("a file added during the copy: nothing is moved", o, kChanged, 0);
  CheckMove("... and the added file is still there", Text(g_src / "item/late.txt") == "late");

  Reset();
  bool once = false;
  on_unlink = [&](const std::string& p) {
    if (once || p.find(g_src.string()) != 0) return;
    once = true;
    Write(g_src / "item/sub/late.txt", "late");
    fs::create_directories(g_src / "item/new/deep");
    Write(g_src / "item/new/deep/x", "x");
  };
  o = Move();
  CheckMove("files added while the originals are removed survive, and are named",
        !o.gone && Text(g_src / "item/sub/late.txt") == "late" && Text(g_src / "item/new/deep/x") == "x" &&
            !fs::exists(g_src / "item/a.bin") && Text(g_dst / "item/a.bin") == kBig &&
            Has(o, "item/sub/late.txt changed or was added") && Has(o, "item/new changed or was added"), Say(o));

  // ---- changed files
  Reset();
  AtRead(2, [] {  // all of them: one is being read, whatever order the drive lists them in
    for (const char* f : {"item/a.bin", "item/sub/b.bin", "item/sub/c.txt"}) std::ofstream(g_src / f, std::ios::app) << "more";
  });
  o = Move();
  CheckMove("a file written during the copy: nothing is moved",
        !o.gone && Text(g_src / "item/a.bin") == kBig + "more" && !fs::exists(g_dst / "item") && Has(o, kChanged), Say(o));

  Reset();
  once = false;
  on_read = [&](int) {  // all of a.bin is copied; same size, its old date put back
    std::error_code none;
    if (once || fs::file_size(g_dst / "item/a.bin", none) != kBig.size()) return errno = 0, void();
    once = true;
    struct stat st;
    std::string p = (g_src / "item/a.bin").string();
    stat(p.c_str(), &st);
    std::string other = kBig;
    other[0] = 'X';
    Write(p, other);
    struct timeval tv[2] = {{st.st_atime, 0}, {st.st_mtime, 0}};
    utimes(p.c_str(), tv);
    errno = 0;
  };
  o = Move();
  CheckMove("a file rewritten with its old size and date: nothing is moved",
        once && !o.gone && Text(g_src / "item/a.bin")[0] == 'X' && !fs::exists(g_dst / "item") && Has(o, kChanged),
        Say(o));

  Reset();
  once = false;
  on_unlink = [&](const std::string& p) {
    if (once || p.find(g_src.string()) != 0) return;
    once = true;
    for (const char* f : {"item/a.bin", "item/sub/b.bin", "item/sub/c.txt"})
      if (p != (g_src / f).string()) std::ofstream(g_src / f, std::ios::app) << "more";
  };
  o = Move();
  int kept = 0;
  for (const char* f : {"item/a.bin", "item/sub/b.bin", "item/sub/c.txt"})
    kept += fs::exists(g_src / f) && Has(o, std::string(f) + " changed or was added");
  CheckMove("files written while the originals are removed survive, and are named", !o.gone && kept >= 2, Say(o));

  // ---- interrupted reads
  Reset();
  on_readdir = [](const char* n) { return !std::strcmp(n, "c.txt") || !std::strcmp(n, "b.bin"); };
  o = Move();
  CheckKept("a folder that cannot be listed to its end: nothing is moved", o, kIncomplete, 1);

  Reset();
  int lists = 0;
  on_readdir = [&](const char* n) { return !std::strcmp(n, "c.txt") && ++lists == 2; };
  o = Move();
  CheckKept("... nor when only the check after the copy fails", o, kIncomplete, 1);

  Reset();
  int reads = 0;
  on_read = [&](int) { errno = ++reads == 3 ? EIO : 0; };
  CheckKept("a read error: nothing is moved", Move(), kIncomplete, 1);

  Reset();
  short_read = true;
  CheckKept("a file that ends early: nothing is moved", Move(), kIncomplete, 1);

  // ---- cancel
  Reset();
  AtRead(3, [] { g_mover->Cancel(); });
  o = Move();
  CheckKept("cancel during the copy: nothing is moved", o, "", 0);
  CheckMove("... and it counts as cancelled", o.cancelled);

  Reset();
  lists = 0;
  on_readdir = [&](const char* n) {
    if (!std::strcmp(n, "c.txt") && ++lists == 2) g_mover->Cancel();
    return false;
  };
  CheckKept("cancel during the check after the copy: nothing is moved", Move(), "", 0);

  Reset();
  on_unlink = [](const std::string&) { g_mover->Cancel(); };
  o = Move();
  CheckMove("cancel once the originals are being removed: the move finishes",
        o.gone && !o.errors && Text(g_dst / "item/a.bin") == kBig, Say(o));

  // ---- undoing a copy
  Reset();
  on_rename = [](const std::string&, const std::string& dst) {  // after the check that nothing is there
    fs::create_directories(dst);
    Write(fs::path(dst) / "theirs.txt", "theirs");
  };
  o = Move();
  CheckMove("a folder of the same name made meanwhile is not removed",
        !o.gone && SourceWhole() && Text(g_dst / "item/theirs.txt") == "theirs" && o.errors == 1, Say(o));

  Reset();
  reads = 0;
  on_read = [&](int) {
    if (++reads == 3) Write(g_dst / "item/theirs.txt", "theirs");
    errno = reads == 3 ? EIO : 0;
  };
  o = Move();
  CheckMove("undoing a copy keeps a file something else put in it, and says so",
        !o.gone && SourceWhole() && Text(g_dst / "item/theirs.txt") == "theirs" && !fs::exists(g_dst / "item/a.bin") &&
            !fs::exists(g_dst / "item/sub") && Has(o, kLeft), Say(o));

  Reset();
  on_readdir = [&, n = 0](const char* name) mutable {  // the check after the copy
    if (std::strcmp(name, "c.txt") || ++n != 2) return false;
    fs::remove(g_dst / "item/a.bin");
    Write(g_dst / "item/a.bin", "theirs");
    return true;
  };
  o = Move();
  CheckMove("undoing a copy keeps a file that replaced a copied one",
        !o.gone && SourceWhole() && Text(g_dst / "item/a.bin") == "theirs" && Has(o, kLeft), Say(o));

  // ---- same drive
  if (argc == 1) {
    Reset();
    cross = false;
    o = Move();
    CheckMove("a move within a drive still renames", o.gone && !o.errors && Text(g_dst / "item/a.bin") == kBig, Say(o));
  }

  fs::remove_all(tmpl);
  fs::remove_all(g_dst);
  std::printf(failed ? "%d failed\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
