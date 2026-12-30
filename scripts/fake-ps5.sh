#!/bin/sh
# Try the UI in a browser without a PS5: builds a folder that looks like the
# PS5's /user partition, out of sparse files (hundreds of GB on paper, almost
# nothing on disk), then serves the app on it from web/ so edits show up on
# reload.
#
#   scripts/fake-ps5.sh          # then open the address it prints
#   scripts/fake-ps5.sh --fresh  # build the fake tree again
#
# The tree lives in build-desktop/fake-ps5 (ignored by git). Pick the storage
# named "user" on the start screen.
set -eu
cd "$(dirname "$0")/.."
ROOT=build-desktop/fake-ps5/user

# A file of $2 MB that takes no space on disk.
f() { mkdir -p "$(dirname "$ROOT/$1")"; dd if=/dev/null of="$ROOT/$1" bs=1048576 seek="$2" 2>/dev/null; }

if [ "${1:-}" = "--fresh" ]; then rm -rf build-desktop/fake-ps5; fi
if [ ! -d "$ROOT" ]; then
  echo "Building the fake PS5 tree in $ROOT"
  # Installed games: app/<title id>/...
  f app/PPSA01234/sce_sys/param.json 1
  f app/PPSA01234/pak/data0.psarc 61440
  f app/PPSA01234/pak/data1.psarc 40960
  f app/PPSA01234/pak/movies.psarc 12288
  f app/PPSA05678/data.pak 81920
  f app/PPSA05678/patch.pak 9216
  # A long name with a game under it: the title above the chart must wrap clear of it.
  f app/PPSA05678/streaming_texture_archive_for_cinematics_4k_hdr_remastered_final_build_v2_part_one.pak 92160
  f app/PPSA09999/content/world.bin 30720
  f app/PPSA09999/content/audio.bin 8192
  # A second name (hard link) of the same file: its space counts once.
  ln "$ROOT/app/PPSA09999/content/world.bin" "$ROOT/app/PPSA09999/content/world_backup.bin"
  f app/CUSA11111/eboot.bin 512
  f app/CUSA11111/assets.dat 14336
  # Patches and add-ons
  f patch/PPSA01234/patch.pkg 6144
  f addcont/PPSA05678/DLC0001/ac.pkg 3072
  # Game data and saves
  f data/PPSA01234/cache/shader.cache 20480
  f data/PPSA05678/savedata/save0.dat 64
  f data/homebrew/emu/roms/big.iso 45056
  f data/homebrew/emu/roms/small.iso 4096
  # A split package: its parts are not copies of the game (Clean Up).
  f data/homebrew/PPSA04321-game.pkg.part0 4096
  f data/homebrew/PPSA04321-game.pkg.part1 2048
  f data/playden/games/GAME0001/game.pkg 25600
  # Downloads, captures and the rest
  f download/0/PPSA07777.pkg 3430
  f av_contents/video/clip1.mp4 1200
  f av_contents/video/clip2.mp4 860
  f av_contents/photo/shot1.jpg 4
  f playgo/PPSA01234/chunks.dat 442
  f home/10000000/settings.dat 164
  f appmeta/PPSA01234/icon0.png 2
  f appmeta/PPSA05678/icon0.png 2
  f devlog/app/log.txt 17
  f trophy2/data/trophy.dat 13
  for i in 1 2 3 4 5 6 7 8 9 10 11 12; do f "download/tmp/part$i.tmp" $((i * 37)); done
fi

[ -x build-desktop/disk-space-analyzer ] || make desktop
exec ./build-desktop/disk-space-analyzer --web web "$PWD/$ROOT"
