// SPDX-License-Identifier: GPL-3.0-or-later
// A game dump stored as one file: a package (.pkg, PkgFile) or a disk image
// (.exfat, .ffpkg, .ffpfs, .ffpfsc, DiskImage). Its name, title ID and cover
// come from the game's own sce_sys/param.json / param.sfo and icon0.png
// inside it, never from the network.
//
// The module, src/game_dump/:
//   game_dump  this base class, and the one entry point: OpenGameDump()
//   pkg_file   PS4 / PS5 packages (.pkg)
//   disk_image exFAT, UFS2 and PFS images, PFSC compression (.exfat, .ffpkg,
//              .ffpfs, .ffpfsc)
//   param      param.json / param.sfo: title, title ID, kind of app (also
//              for installed games)
#pragma once

#include <memory>
#include <string>

class GameDump {
 public:
  virtual ~GameDump() = default;

  // Reads the dump's metadata. False when `path` is not such a dump, or one
  // without a readable param.json / param.sfo.
  virtual bool Open(const std::string& path) = 0;

  const std::string& title() const { return title_; }        // "" when the param has none
  const std::string& title_id() const { return title_id_; }  // "PPSA15508", or ""
  const std::string& platform() const { return platform_; }  // "PS5", "PS4" or ""
  virtual bool has_icon() const = 0;
  // The cover, a PNG. False when the dump has none.
  virtual bool ReadIcon(std::string* png) const = 0;

 protected:
  std::string title_, title_id_, platform_;
};

// True for a file name with a dump's extension, any case.
bool IsDumpName(const std::string& name);

// The dump at `path`, read (Open() succeeded), or nullptr.
std::unique_ptr<GameDump> OpenGameDump(const std::string& path);
