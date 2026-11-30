// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_dump/disk_image.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <list>

#include "game_dump/param.h"

namespace disk_image {

namespace {

const uint64_t kHole = UINT64_MAX;          // a run with no data: zeros
const uint64_t kMaxDir = 16 << 20;          // the most of a directory read
const uint64_t kMaxParam = 4 << 20;         // param.json / param.sfo
const uint64_t kMaxIcon = 32 << 20;         // icon0.png
const uint64_t kMaxSteps = 1 << 20;         // cluster chain / directory entries walked
const char kPng[] = "\x89PNG\r\n\x1a\n";

uint16_t Le16(const std::string& s, size_t i) { return (uint16_t)((uint8_t)s[i] | (uint8_t)s[i + 1] << 8); }
uint32_t Le32(const std::string& s, size_t i) {
  return (uint32_t)(uint8_t)s[i] | (uint32_t)(uint8_t)s[i + 1] << 8 | (uint32_t)(uint8_t)s[i + 2] << 16 |
         (uint32_t)(uint8_t)s[i + 3] << 24;
}
uint64_t Le64(const std::string& s, size_t i) { return (uint64_t)Le32(s, i) | (uint64_t)Le32(s, i + 4) << 32; }

bool PowerOfTwo(uint64_t v) { return v && !(v & (v - 1)); }

char Lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool SameName(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++)
    if (Lower(a[i]) != Lower(b[i])) return false;
  return true;
}

std::vector<std::string> Split(const std::string& path) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= path.size()) {
    size_t s = path.find('/', pos);
    if (s == std::string::npos) s = path.size();
    if (s > pos) out.push_back(path.substr(pos, s - pos));
    pos = s + 1;
  }
  return out;
}

void AppendUtf8(std::string& o, uint32_t c) {
  if (c < 0x80) {
    o += (char)c;
  } else if (c < 0x800) {
    o += (char)(0xC0 | (c >> 6));
    o += (char)(0x80 | (c & 0x3F));
  } else {
    o += (char)(0xE0 | (c >> 12));
    o += (char)(0x80 | ((c >> 6) & 0x3F));
    o += (char)(0x80 | (c & 0x3F));
  }
}

}  // namespace

// ---------------------------------------------------------------- sources

// Bytes to read: a file, parts of another source, or a PFSC-compressed one.
class Source {
 public:
  virtual ~Source() = default;
  virtual uint64_t size() const = 0;
  // `n` bytes at `at`; false when any is outside size() or unreadable.
  virtual bool Read(uint64_t at, size_t n, std::string* out) = 0;

  bool ReadAll(uint64_t max, std::string* out) { return size() <= max && Read(0, (size_t)size(), out); }
};

namespace {

class FileSource : public Source {
 public:
  ~FileSource() override {
    if (fd_ >= 0) close(fd_);
  }
  bool Open(const std::string& path) {
    fd_ = open(path.c_str(), O_RDONLY);
    struct stat st;
    if (fd_ < 0 || fstat(fd_, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    size_ = (uint64_t)st.st_size;
    return true;
  }
  uint64_t size() const override { return size_; }
  bool Read(uint64_t at, size_t n, std::string* out) override {
    if (at > size_ || n > size_ - at) return false;
    out->resize(n);
    size_t done = 0;
    while (done < n) {
      ssize_t r = pread(fd_, &(*out)[done], n - done, (off_t)(at + done));
      if (r < 0 && errno == EINTR) continue;
      if (r <= 0) return false;
      done += (size_t)r;
    }
    return true;
  }

 private:
  int fd_ = -1;
  uint64_t size_ = 0;
};

struct Run {
  uint64_t logical, at, len;  // at kHole: zeros
};

void AddRun(std::vector<Run>* runs, uint64_t logical, uint64_t at, uint64_t len) {
  if (!runs->empty()) {
    Run& r = runs->back();
    if (r.logical + r.len == logical && (r.at == kHole ? at == kHole : at != kHole && r.at + r.len == at)) {
      r.len += len;
      return;
    }
  }
  runs->push_back({logical, at, len});
}

// A file's bytes, in runs of a volume's source.
class RunsSource : public Source {
 public:
  RunsSource(Source* base, std::vector<Run> runs, uint64_t size) : base_(base), runs_(std::move(runs)), size_(size) {}
  uint64_t size() const override { return size_; }
  bool Read(uint64_t at, size_t n, std::string* out) override {
    if (at > size_ || n > size_ - at) return false;
    out->assign(n, '\0');
    std::string part;
    uint64_t end = at + n;
    for (const Run& r : runs_) {
      uint64_t a = std::max(at, r.logical), b = std::min(end, r.logical + r.len);
      if (a >= b || r.at == kHole) continue;
      if (!base_->Read(r.at + (a - r.logical), (size_t)(b - a), &part)) return false;
      std::memcpy(&(*out)[a - at], part.data(), part.size());
    }
    return true;
  }

 private:
  Source* base_;
  std::vector<Run> runs_;
  uint64_t size_;
};

// PFSC: a header ("PFSC", block size at 0x0C and 0x10, block table at 0x18,
// data at 0x20, length at 0x28), then a table of block offsets, one more than
// blocks. A block stored at full size is raw, a shorter one zlib.
class PfscSource : public Source {
 public:
  explicit PfscSource(std::unique_ptr<Source> base) : base_(std::move(base)) {}
  // `len`: the file's length, at most the container's.
  bool Init(uint64_t len) {
    std::string h;
    if (!base_->Read(0, 0x30, &h) || Le32(h, 0) != 0x43534650) return false;
    bs_ = Le32(h, 0x0C);
    table_ = Le64(h, 0x18);
    uint64_t logical = Le64(h, 0x28);
    if (!PowerOfTwo(bs_) || bs_ < 0x1000 || bs_ > (1 << 20) || Le64(h, 0x10) != bs_) return false;
    blocks_ = (logical + bs_ - 1) / bs_;
    if (blocks_ > base_->size() || table_ + (blocks_ + 1) * 8 > base_->size()) return false;
    size_ = len && len <= logical ? len : logical;
    return true;
  }
  uint64_t size() const override { return size_; }
  bool Read(uint64_t at, size_t n, std::string* out) override {
    if (at > size_ || n > size_ - at) return false;
    out->resize(n);
    size_t done = 0;
    while (done < n) {
      uint64_t pos = at + done;
      const std::string* block = Block(pos / bs_);
      if (!block) return false;
      size_t off = (size_t)(pos % bs_), m = std::min(n - done, (size_t)(bs_ - off));
      std::memcpy(&(*out)[done], block->data() + off, m);
      done += m;
    }
    return true;
  }

 private:
  const std::string* Block(uint64_t i) {
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
      if (it->first == i) {
        cache_.splice(cache_.begin(), cache_, it);
        return &cache_.front().second;
      }
    std::string span, stored;
    if (i >= blocks_ || !base_->Read(table_ + i * 8, 16, &span)) return nullptr;
    uint64_t start = Le64(span, 0), end = Le64(span, 8);
    if (end <= start || end - start > bs_ || !base_->Read(start, (size_t)(end - start), &stored)) return nullptr;
    std::string plain;
    if (stored.size() == bs_) {
      plain = std::move(stored);
    } else if (!Inflate(stored, &plain)) {
      return nullptr;
    }
    if (cache_.size() >= 4) cache_.pop_back();  // the FAT and a directory, read in turns
    cache_.emplace_front(i, std::move(plain));
    return &cache_.front().second;
  }
  bool Inflate(const std::string& in, std::string* out) {
    z_stream z{};
    if (inflateInit2(&z, MAX_WBITS + 32) != Z_OK) return false;  // zlib or gzip header
    out->assign(bs_, '\0');
    z.next_in = (Bytef*)in.data();
    z.avail_in = (uInt)in.size();
    z.next_out = (Bytef*)&(*out)[0];
    z.avail_out = (uInt)bs_;
    int r = inflate(&z, Z_FINISH);
    bool ok = r == Z_STREAM_END && z.total_out == bs_;
    inflateEnd(&z);
    return ok;
  }

  std::unique_ptr<Source> base_;
  uint64_t bs_ = 0, table_ = 0, blocks_ = 0, size_ = 0;
  std::list<std::pair<uint64_t, std::string>> cache_;  // most recent first
};

}  // namespace

// ---------------------------------------------------------------- volumes

class Volume {
 public:
  virtual ~Volume() = default;
  // The file at `path` ("sce_sys/param.json", any case), or nullptr.
  std::unique_ptr<Source> OpenFile(const std::string& path) {
    Node n = Root();
    for (const std::string& name : Split(path)) {
      if (!n.dir) return nullptr;
      bool found = false;
      for (const Entry& e : List(n))
        if (SameName(e.name, name)) {
          n = e.node;
          found = true;
          break;
        }
      if (!found) return nullptr;
    }
    return n.dir ? nullptr : Open(n);
  }
  // The names of the files in the root folder.
  std::vector<std::string> RootFiles() {
    std::vector<std::string> out;
    for (const Entry& e : List(Root()))
      if (!e.node.dir) out.push_back(e.name);
    return out;
  }

 protected:
  // A file or folder: what each volume needs to find its bytes.
  struct Node {
    bool dir = false;
    uint64_t a = 0, b = 0;  // exFAT: first cluster, length; UFS2, PFS: inode
    bool contiguous = false;  // exFAT: no FAT chain
  };
  struct Entry {
    std::string name;
    Node node;
  };
  virtual Node Root() = 0;
  virtual std::vector<Entry> List(const Node& dir) = 0;
  virtual std::unique_ptr<Source> Open(const Node& file) = 0;
};

namespace {

// exFAT: a boot sector ("EXFAT   " at 3) with the FAT's and the cluster
// heap's places; directories of 32-byte entries: a file entry (0x85), its
// stream extension (0xC0: first cluster, length, no FAT chain) and name
// entries (0xC1, 15 UTF-16 characters each).
class Exfat : public Volume {
 public:
  bool Init(Source* src) {
    src_ = src;
    std::string b;
    if (!src->Read(0, 512, &b) || b.compare(3, 8, "EXFAT   ") != 0) return false;
    unsigned sector_shift = (uint8_t)b[108], cluster_shift = (uint8_t)b[109];
    if (sector_shift < 9 || sector_shift > 12 || sector_shift + cluster_shift > 25) return false;
    uint64_t sector = 1ull << sector_shift;
    cluster_ = sector << cluster_shift;
    fat_ = Le32(b, 80) * sector;
    heap_ = Le32(b, 88) * sector;
    clusters_ = Le32(b, 92);
    root_ = Le32(b, 96);
    return root_ >= 2 && root_ < clusters_ + 2;
  }

 protected:
  Node Root() override {
    Node n;
    n.dir = true;
    n.a = root_;
    n.b = kMaxDir;  // the root has no length: its chain ends it
    return n;
  }

  std::vector<Entry> List(const Node& dir) override {
    std::vector<Entry> out;
    std::unique_ptr<Source> s = Open(dir);
    std::string d;
    if (!s || !s->ReadAll(kMaxDir, &d)) return out;
    for (size_t i = 0; i + 32 <= d.size();) {
      uint8_t type = (uint8_t)d[i];
      if (type == 0) break;  // the end of the directory
      size_t secondary = type == 0x85 ? (uint8_t)d[i + 1] : 0;
      if (type != 0x85 || secondary < 2 || i + (secondary + 1) * 32 > d.size() || (uint8_t)d[i + 32] != 0xC0) {
        i += 32;
        continue;
      }
      const size_t st = i + 32;
      Entry e;
      e.node.dir = Le16(d, i + 4) & 0x10;
      e.node.contiguous = d[st + 1] & 2;
      e.node.a = Le32(d, st + 20);
      e.node.b = Le64(d, st + 24);
      size_t chars = (uint8_t)d[st + 3];
      for (size_t k = 2; k <= secondary && chars; k++) {
        size_t ne = i + k * 32;
        if ((uint8_t)d[ne] != 0xC1) break;
        for (size_t c = 0; c < 15 && chars; c++, chars--) AppendUtf8(e.name, Le16(d, ne + 2 + c * 2));
      }
      out.push_back(std::move(e));
      i += (secondary + 1) * 32;
    }
    return out;
  }

  std::unique_ptr<Source> Open(const Node& n) override {
    std::vector<Run> runs;
    uint64_t len = n.b, have = 0;
    if (n.a < 2) return len ? nullptr : std::make_unique<RunsSource>(src_, runs, 0);
    if (n.contiguous) {
      if (n.a - 2 + (len + cluster_ - 1) / cluster_ > clusters_) return nullptr;
      AddRun(&runs, 0, At(n.a), len);
      return std::make_unique<RunsSource>(src_, std::move(runs), len);
    }
    std::string next;
    for (uint64_t c = n.a, steps = 0; have < len; steps++) {
      if (c < 2 || c >= clusters_ + 2 || steps > kMaxSteps) return nullptr;
      AddRun(&runs, have, At(c), cluster_);
      have += cluster_;
      if (!src_->Read(fat_ + c * 4, 4, &next)) return nullptr;
      c = Le32(next, 0);
      if (c >= 0xFFFFFFF7) break;  // the chain's end (or a bad cluster)
    }
    len = std::min(len, have);
    return std::make_unique<RunsSource>(src_, std::move(runs), len);
  }

 private:
  uint64_t At(uint64_t cluster) const { return heap_ + (cluster - 2) * cluster_; }

  Source* src_ = nullptr;
  uint64_t cluster_ = 0, fat_ = 0, heap_ = 0, clusters_ = 0, root_ = 0;
};

// UFS2: the superblock at 64 KiB (or 256 KiB), magic 0x19540119 at 1372;
// inodes of 256 bytes in each cylinder group's inode blocks; 12 direct block
// pointers, then single and double indirect ones; root inode 2.
class Ufs2 : public Volume {
 public:
  bool Init(Source* src) {
    src_ = src;
    std::string sb;
    for (uint64_t at : {65536ull, 262144ull}) {
      if (!src->Read(at, 1376, &sb) || Le32(sb, 1372) != 0x19540119) continue;
      bsize_ = Le32(sb, 48);
      fsize_ = Le32(sb, 52);
      frag_ = Le32(sb, 56);
      ncg_ = Le32(sb, 44);
      ipg_ = Le32(sb, 184);
      fpg_ = Le32(sb, 188);
      iblkno_ = Le32(sb, 16);
      return PowerOfTwo(bsize_) && bsize_ >= 4096 && bsize_ <= 65536 && PowerOfTwo(fsize_) && fsize_ >= 512 &&
             fsize_ * frag_ == bsize_ && ncg_ && ipg_ && fpg_;
    }
    return false;
  }

 protected:
  Node Root() override {
    Node n;
    n.dir = true;
    n.a = 2;
    return n;
  }

  std::vector<Entry> List(const Node& dir) override {
    std::vector<Entry> out;
    std::unique_ptr<Source> s = Open(dir);
    std::string d;
    if (!s || !s->ReadAll(kMaxDir, &d)) return out;
    // struct direct: inode, record length, type (4 folder), name length, name.
    for (size_t i = 0; i + 8 <= d.size();) {
      uint32_t ino = Le32(d, i);
      size_t len = Le16(d, i + 4), name = (uint8_t)d[i + 7];
      if (len < 8 || i + len > d.size() || 8 + name > len) {
        i = (i / 512 + 1) * 512;  // a damaged record: the next directory block
        continue;
      }
      if (ino) {
        Entry e;
        e.name = d.substr(i + 8, name);
        e.node.a = ino;
        e.node.dir = d[i + 6] == 4;
        if (e.name != "." && e.name != "..") out.push_back(std::move(e));
      }
      i += len;
    }
    return out;
  }

  std::unique_ptr<Source> Open(const Node& n) override {
    std::string ino;
    if (n.a / ipg_ >= ncg_) return nullptr;
    uint64_t per = bsize_ / 256, cg = n.a / ipg_, in = n.a % ipg_;
    uint64_t block = fpg_ * cg + iblkno_ + in / per * frag_;
    if (!src_->Read(block * fsize_ + in % per * 256, 256, &ino)) return nullptr;
    uint16_t type = Le16(ino, 0) & 0170000;
    uint64_t size = Le64(ino, 16);
    if ((type != 0040000 && type != 0100000) || size > (type == 0040000 ? kMaxDir : kMaxIcon)) return nullptr;
    std::vector<Run> runs;
    uint64_t nindir = bsize_ / 8, blocks = (size + bsize_ - 1) / bsize_;
    std::string ind1, ind2;
    uint64_t ind2_at = kHole;
    for (uint64_t i = 0; i < blocks; i++) {
      uint64_t p;
      if (i < 12) {
        p = Le64(ino, 112 + i * 8);
      } else if (i - 12 < nindir) {
        if (ind1.empty() && !Pointers(Le64(ino, 208), &ind1)) return nullptr;
        p = Le64(ind1, (i - 12) * 8);
      } else if (i - 12 - nindir < nindir * nindir) {
        uint64_t k = i - 12 - nindir;
        if (ind2.empty() && !Pointers(Le64(ino, 216), &ind2)) return nullptr;
        uint64_t at = Le64(ind2, k / nindir * 8);
        if (at != ind2_at && !Pointers(at, &ind1)) return nullptr;
        ind2_at = at;
        p = Le64(ind1, k % nindir * 8);
      } else {
        return nullptr;
      }
      AddRun(&runs, i * bsize_, p ? p * fsize_ : kHole, std::min(bsize_, size - i * bsize_));
    }
    return std::make_unique<RunsSource>(src_, std::move(runs), size);
  }

 private:
  // A block of block pointers; zeros for none.
  bool Pointers(uint64_t block, std::string* out) {
    if (!block) {
      out->assign(bsize_, '\0');
      return true;
    }
    return src_->Read(block * fsize_, (size_t)bsize_, out);
  }

  Source* src_ = nullptr;
  uint64_t bsize_ = 0, fsize_ = 0, frag_ = 0, ncg_ = 0, ipg_ = 0, fpg_ = 0, iblkno_ = 0;
};

// PFS: a header (version 1 or 2, magic 20130315, mode at 0x1C, block size
// at 0x20, inode count at 0x30), the inode table from block 1 (0xA8 bytes
// each, never across blocks), then directories of entries (inode, type 2
// file / 3 folder, name length, entry length, name). The super-root, inode 0,
// lists "uroot": the image's root. A file's blocks are one run from db[0]
// (db[1] -1, as MkPFS writes them) or listed in db[] and one indirect block.
// A compressed file (flag 1) is PFSC.
class Pfs : public Volume {
 public:
  bool Init(Source* src) {
    src_ = src;
    std::string h;
    if (!src->Read(0, 0x50, &h)) return false;
    uint64_t version = Le64(h, 0);
    if ((version != 1 && version != 2) || Le64(h, 8) != 20130315) return false;
    if (Le16(h, 0x1C) & (0x1 | 0x2 | 0x4)) return false;  // signed, 64-bit inodes, encrypted
    bs_ = Le32(h, 0x20);
    inodes_ = Le64(h, 0x30);
    if (!PowerOfTwo(bs_) || bs_ < 0x1000 || bs_ > 0x10000 || !inodes_ || inodes_ > kMaxSteps) return false;
    Node super;
    super.dir = true;
    uint64_t sr = Le64(h, 0x48);
    super.a = sr < inodes_ ? sr : 0;
    for (const Entry& e : List(super))
      if (e.node.dir && e.name == "uroot") {
        root_ = e.node;
        return true;
      }
    return false;
  }

 protected:
  Node Root() override { return root_; }

  std::vector<Entry> List(const Node& dir) override {
    std::vector<Entry> out;
    std::unique_ptr<Source> s = Open(dir);
    std::string d;
    if (!s || !s->ReadAll(kMaxDir, &d)) return out;
    for (size_t i = 0; i + 16 <= d.size();) {
      uint32_t ino = Le32(d, i), type = Le32(d, i + 4), name = Le32(d, i + 8), len = Le32(d, i + 12);
      if (!len) {
        i = (i / bs_ + 1) * bs_;  // the rest of this block is unused
        continue;
      }
      if (len < 16 + (uint64_t)name || i + len > d.size()) break;
      if (type == 2 || type == 3) {
        Entry e;
        e.name = d.substr(i + 16, name);
        e.node.a = ino;
        e.node.dir = type == 3;
        out.push_back(std::move(e));
      }
      i += len;
    }
    return out;
  }

  std::unique_ptr<Source> Open(const Node& n) override {
    if (n.a >= inodes_) return nullptr;
    uint64_t per = bs_ / 0xA8;
    std::string ino;
    if (!src_->Read((1 + n.a / per) * bs_ + n.a % per * 0xA8, 0xA8, &ino)) return nullptr;
    uint16_t mode = Le16(ino, 0);
    if (!(mode & (n.dir ? 0x4000 : 0x8000))) return nullptr;
    bool compressed = Le32(ino, 4) & 1;
    // MkPFS keeps the stored size first and the file's second, Sony the other way.
    uint64_t a = Le64(ino, 8), b = Le64(ino, 16);
    uint64_t stored = compressed ? std::min(a, b) : a, len = compressed ? std::max(a, b) : a;
    uint64_t blocks = (stored + bs_ - 1) / bs_;
    auto db = [&](size_t k) { return (int32_t)Le32(ino, 0x64 + k * 4); };
    std::vector<Run> runs;
    if (blocks <= 1 || db(1) == -1) {
      if (stored && (db(0) <= 0 || db(0) * bs_ + stored > src_->size())) return nullptr;
      AddRun(&runs, 0, (uint64_t)db(0) * bs_, stored);
    } else {
      std::string ind;
      for (uint64_t i = 0; i < blocks; i++) {
        int64_t p;
        if (i < 12) {
          p = db(i);
        } else if (i - 12 < bs_ / 4) {
          int32_t ib = (int32_t)Le32(ino, 0x94);
          if (ind.empty() && (ib <= 0 || !src_->Read((uint64_t)ib * bs_, (size_t)bs_, &ind))) return nullptr;
          p = (int32_t)Le32(ind, (i - 12) * 4);
        } else {
          return nullptr;
        }
        if (p <= 0) return nullptr;
        AddRun(&runs, i * bs_, (uint64_t)p * bs_, std::min(bs_, stored - i * bs_));
      }
    }
    auto file = std::make_unique<RunsSource>(src_, std::move(runs), stored);
    if (!compressed) return file;
    auto pfsc = std::make_unique<PfscSource>(std::move(file));
    if (!pfsc->Init(len)) return nullptr;
    return pfsc;
  }

 private:
  Source* src_ = nullptr;
  uint64_t bs_ = 0, inodes_ = 0;
  Node root_;
};

// The volume on `src`, told by its bytes.
std::unique_ptr<Volume> OpenVolume(Source* src, std::string* format) {
  std::unique_ptr<Volume> v;
  if (auto exfat = std::make_unique<Exfat>(); exfat->Init(src)) {
    *format = "exfat";
    v = std::move(exfat);
  } else if (auto ufs2 = std::make_unique<Ufs2>(); ufs2->Init(src)) {
    *format = "ufs2";
    v = std::move(ufs2);
  } else if (auto pfs = std::make_unique<Pfs>(); pfs->Init(src)) {
    *format = "pfs";
    v = std::move(pfs);
  }
  return v;
}

bool ReadFile(Volume* v, const std::string& path, uint64_t max, std::string* out) {
  std::unique_ptr<Source> s = v->OpenFile(path);
  return s && s->ReadAll(max, out);
}

// What a .ffpfsc holds in its root: an image.
bool IsNestedImage(const std::string& name) {
  if (SameName(name, "pfs_image.dat")) return true;
  size_t dot = name.rfind('.');
  if (dot == std::string::npos) return false;
  std::string ext = name.substr(dot + 1);
  for (const char* e : {"exfat", "ffpkg", "ffpfs", "ufs2"})
    if (SameName(ext, e)) return true;
  return false;
}

}  // namespace

}  // namespace disk_image

using namespace disk_image;

DiskImage::DiskImage() = default;
DiskImage::~DiskImage() = default;

bool DiskImage::Open(const std::string& path) {
  volumes_.clear();
  sources_.clear();
  title_.clear(), title_id_.clear(), platform_.clear(), format_.clear();
  has_icon_ = false;

  auto file = std::make_unique<FileSource>();
  if (!file->Open(path)) return false;
  sources_.push_back(std::move(file));
  std::unique_ptr<Volume> v = OpenVolume(sources_.back().get(), &format_);
  if (!v) return false;

  std::string json, sfo;
  for (int depth = 0;; depth++) {
    ReadFile(v.get(), "sce_sys/param.json", kMaxParam, &json);
    if (json.empty()) ReadFile(v.get(), "sce_sys/param.sfo", kMaxParam, &sfo);
    if (!json.empty() || !sfo.empty() || format_.compare(format_.size() - 3, 3, "pfs") != 0 || depth == 3) break;
    // No game in the PFS: an image in its root (a .ffpfsc, MkPFS's exFAT in a PFS).
    std::unique_ptr<Source> inner;
    std::unique_ptr<Volume> iv;
    std::string fmt;
    for (const std::string& name : v->RootFiles()) {
      if (!IsNestedImage(name) || !(inner = v->OpenFile(name))) continue;
      if ((iv = OpenVolume(inner.get(), &fmt))) break;
    }
    if (!iv) break;
    volumes_.push_back(std::move(v));
    sources_.push_back(std::move(inner));
    v = std::move(iv);
    format_ += "/" + fmt;
  }
  if (!json.empty()) {
    title_ = TitleFromParamJson(json);
    title_id_ = TitleIdFromParamJson(json);
    platform_ = "PS5";
  } else if (!sfo.empty()) {
    title_ = TitleFromParamSfo(sfo);
    title_id_ = TitleIdFromParamSfo(sfo);
    platform_ = "PS4";
  }
  std::unique_ptr<Source> icon = v->OpenFile("sce_sys/icon0.png");
  std::string sig;
  has_icon_ = icon && icon->size() <= kMaxIcon && icon->Read(0, 8, &sig) && sig == std::string(kPng, 8);
  volumes_.push_back(std::move(v));
  return !json.empty() || !sfo.empty();
}

bool DiskImage::ReadIcon(std::string* png) const {
  return has_icon_ && ReadFile(volumes_.back().get(), "sce_sys/icon0.png", kMaxIcon, png);
}
