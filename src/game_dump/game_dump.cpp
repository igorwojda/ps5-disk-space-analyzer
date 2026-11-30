// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_dump/game_dump.h"

#include "game_dump/disk_image.h"
#include "game_dump/pkg_file.h"

namespace {

// The extension after the last dot, lower case.
std::string Extension(const std::string& name) {
  size_t dot = name.rfind('.');
  std::string ext = dot == std::string::npos ? "" : name.substr(dot + 1);
  for (char& c : ext)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return ext;
}

bool IsImageExtension(const std::string& ext) {
  return ext == "exfat" || ext == "ffpkg" || ext == "ffpfs" || ext == "ffpfsc";
}

}  // namespace

bool IsDumpName(const std::string& name) {
  std::string ext = Extension(name);
  return ext == "pkg" || IsImageExtension(ext);
}

std::unique_ptr<GameDump> OpenGameDump(const std::string& path) {
  std::string ext = Extension(path.substr(path.rfind('/') + 1));
  std::unique_ptr<GameDump> dump;
  if (ext == "pkg") dump = std::make_unique<PkgFile>();
  else if (IsImageExtension(ext)) dump = std::make_unique<DiskImage>();
  if (!dump || !dump->Open(path)) return nullptr;
  return dump;
}
