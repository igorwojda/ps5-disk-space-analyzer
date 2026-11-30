// SPDX-License-Identifier: GPL-3.0-or-later
// A game dump as a disk image, the formats ShadowMountPlus mounts:
//   .exfat   exFAT
//   .ffpkg   UFS2
//   .ffpfs   PFS, unsigned and unencrypted (MkPFS); files may be compressed
//   .ffpfsc  PFS holding one compressed image (.exfat, .ffpkg, .ffpfs or
//            pfs_image.dat) in its root; MkPFS also wraps an exFAT image in
//            a PFS this way and names it .ffpfs. Up to 3 levels are opened.
// The game sits at the image root: /sce_sys/param.json (or param.sfo) and
// /sce_sys/icon0.png. The format is told by the bytes, not the extension.
// Only the few blocks on the way to those files are read.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "game_dump/game_dump.h"

namespace disk_image {
class Source;
class Volume;
}  // namespace disk_image

class DiskImage : public GameDump {
 public:
  DiskImage();
  ~DiskImage() override;

  bool Open(const std::string& path) override;
  bool has_icon() const override { return has_icon_; }
  bool ReadIcon(std::string* png) const override;

  // "exfat", "ufs2", "pfs"; an image inside another after a slash ("pfs/exfat").
  const std::string& format() const { return format_; }

 private:
  // Sources and volumes, outermost first: a .ffpfsc's image inside an image.
  std::vector<std::unique_ptr<disk_image::Source>> sources_;
  std::vector<std::unique_ptr<disk_image::Volume>> volumes_;
  std::string format_;
  bool has_icon_ = false;
};
