// SPDX-License-Identifier: GPL-3.0-or-later
#include "pkg_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

#include "games.h"

namespace {

const uint32_t kCntMagic = 0x7F434E54;  // "\x7FCNT"
const uint32_t kFihMagic = 0x7F464948;  // "\x7FFIH"
const uint32_t kLihMagic = 0x7F4C4948;  // "\x7FLIH"
const uint32_t kHeaderSize = 0xA0;
const uint32_t kEntrySize = 0x20;
const uint32_t kMaxEntries = 65536;
const uint32_t kEntryParamSfo = 0x1000;
const uint32_t kEntryIcon = 0x1200;
const uint32_t kEntryIconLast = 0x121F;  // the localized copies
const uint32_t kEntryParamJson = 0x2000;
const uint32_t kEncrypted = 0x80000000;
const uint32_t kMaxParam = 4 << 20;
const uint32_t kMaxIcon = 32 << 20;
const char kPng[] = "\x89PNG\r\n\x1a\n";

uint32_t Be32(const std::string& s, size_t i) {
  return (uint32_t)(uint8_t)s[i] << 24 | (uint32_t)(uint8_t)s[i + 1] << 16 | (uint32_t)(uint8_t)s[i + 2] << 8 |
         (uint32_t)(uint8_t)s[i + 3];
}
uint64_t Le64(const std::string& s, size_t i) {
  uint64_t v = 0;
  for (int k = 7; k >= 0; k--) v = v << 8 | (uint8_t)s[i + k];
  return v;
}

bool InRange(uint64_t offset, uint64_t size, uint64_t total) { return offset <= total && size <= total - offset; }

// "EP9000-PPSA15508_00-ASTROSPLAYROOM00": the title ID is the second part.
std::string TitleIdOf(const std::string& content_id) {
  std::string id = content_id.size() >= 16 ? content_id.substr(7, 9) : "";
  return IsTitleId(id) ? id : "";
}

}  // namespace

bool PkgFile::Open(const std::string& path) {
  *this = PkgFile();
  path_ = path;
  struct stat st;
  if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
  size_ = (uint64_t)st.st_size;
  return Load();
}

bool PkgFile::Parse(const std::string& data) {
  *this = PkgFile();
  in_memory_ = true;
  mem_ = data;
  size_ = data.size();
  return Load();
}

bool PkgFile::ReadAt(uint64_t offset, uint32_t size, std::string* out) const {
  if (!InRange(offset, size, size_)) return false;
  if (in_memory_) {
    out->assign(mem_, (size_t)offset, size);
    return true;
  }
  int fd = open(path_.c_str(), O_RDONLY);
  if (fd < 0) return false;
  out->resize(size);
  size_t done = 0;
  while (done < size) {
    ssize_t n = pread(fd, &(*out)[done], size - done, (off_t)(offset + done));
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    done += (size_t)n;
  }
  close(fd);
  return done == size;
}

bool PkgFile::Load() {
  std::string h;
  if (!ReadAt(0, kHeaderSize, &h)) return false;
  uint32_t magic = Be32(h, 0);
  uint64_t base = 0;  // where the CNT header is: entry offsets count from there
  if (magic == kFihMagic) base = Le64(h, 0x58);
  else if (magic == kLihMagic) base = Le64(h, 0x30);
  else if (magic != kCntMagic) return false;
  platform_ = magic == kCntMagic ? "PS4" : "PS5";
  if (base && (!ReadAt(base, kHeaderSize, &h) || Be32(h, 0) != kCntMagic)) return false;

  content_id_ = h.substr(0x40, 36);
  content_id_.resize(content_id_.find('\0') == std::string::npos ? 36 : content_id_.find('\0'));
  title_id_ = TitleIdOf(content_id_);

  uint32_t count = Be32(h, 0x10), table = Be32(h, 0x18);
  std::string entries;
  if (!count || count > kMaxEntries || !ReadAt(base + table, count * kEntrySize, &entries)) return false;

  uint64_t sfo_at = 0, json_at = 0;
  uint32_t sfo_size = 0, json_size = 0;
  for (uint32_t i = 0; i < count; i++) {
    size_t e = (size_t)i * kEntrySize;
    uint32_t id = Be32(entries, e), flags = Be32(entries, e + 0x08);
    uint64_t at = base + Be32(entries, e + 0x10);
    uint32_t size = Be32(entries, e + 0x14);
    if ((flags & kEncrypted) || !size || !InRange(at, size, size_)) continue;
    if (id == kEntryParamSfo && size <= kMaxParam) {
      sfo_at = at, sfo_size = size;
    } else if (id == kEntryParamJson && size <= kMaxParam) {
      json_at = at, json_size = size;
    } else if (id >= kEntryIcon && id <= kEntryIconLast && size <= kMaxIcon && (id == kEntryIcon || !icon_size_)) {
      // icon0.png, else the first localized one; only a real PNG.
      std::string sig;
      if (ReadAt(at, 8, &sig) && sig == std::string(kPng, 8)) icon_offset_ = at, icon_size_ = size;
    }
  }

  // A PS5 package's param.json, else its (or a PS4 one's) param.sfo.
  std::string param;
  if (json_size && ReadAt(json_at, json_size, &param)) {
    platform_ = "PS5";
    title_ = TitleFromParamJson(param);
  }
  if (title_.empty() && sfo_size && ReadAt(sfo_at, sfo_size, &param)) title_ = TitleFromParamSfo(param);
  return json_size || sfo_size;
}

bool PkgFile::ReadIcon(std::string* png) const {
  return icon_size_ && ReadAt(icon_offset_, icon_size_, png);
}
