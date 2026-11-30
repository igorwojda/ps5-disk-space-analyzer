// SPDX-License-Identifier: GPL-3.0-or-later
// A PS4 or PS5 package (.pkg): the game's name, title ID and cover, read from
// the package's own param.sfo / param.json and icon0.png. Only the header,
// the entry table and those entries are read: a few KB of a 100 GB file.
//
// Layout (all big-endian):
//   PS4: "\x7FCNT" header at 0.
//   PS5: "\x7FFIH" (CNT header offset, LE64 at 0x58) or "\x7FLIH" (at 0x30).
//   CNT header: entry count at 0x10, entry table offset at 0x18,
//   content ID (36 chars, "EP9000-PPSA15508_00-...") at 0x40.
//   Entry (0x20 bytes): ID at 0x00, flags at 0x08 (0x80000000: encrypted),
//   data offset at 0x10 and size at 0x14, from the CNT header.
//   Entry IDs: 0x1000 param.sfo, 0x2000 param.json, 0x1200 icon0.png,
//   0x1201-0x121F its localized copies.
// Encrypted entries are skipped: those packages have no readable name.
#pragma once

#include <cstdint>
#include <string>

#include "game_dump/game_dump.h"

class PkgFile : public GameDump {
 public:
  bool Open(const std::string& path) override;

  const std::string& content_id() const { return content_id_; }
  bool has_icon() const override { return icon_size_ != 0; }
  bool ReadIcon(std::string* png) const override;

  // Exposed for tests: the same, from a package already in memory.
  bool Parse(const std::string& data);

 private:
  // Reads `size` bytes at `offset` of the package into `out`.
  bool ReadAt(uint64_t offset, uint32_t size, std::string* out) const;
  bool Load();

  std::string path_;
  bool in_memory_ = false;  // Parse(): read from mem_, else from path_
  std::string mem_;
  uint64_t size_ = 0;
  std::string content_id_;
  uint64_t icon_offset_ = 0;
  uint32_t icon_size_ = 0;
};
