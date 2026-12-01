# Disk Space Analyzer for PS5

**Running out of space on your PS5? Find out where it went.**

The PS5 storage screen lumps a lot of data under "Other", and that "Other" can
take up a big part of your drive with no way to see what is in it. Disk Space
Analyzer is a handy PS5 utility that shows which games and folders are taking
up space, so you can choose what to remove.

![Choose a storage to scan](docs/screenshots/home.png)

## What you can do

- 🔍 **Scan any drive:** to see where the space goes, as a map of boxes
  sized by space (or rings: switch with the button at the right end of the
  menu above the list) beside each list.
- 🎮 **Check each game's real size:** the game, its updates, add-ons, saves,
  screenshots, clips and downloads, all added up in one place, with the game's
  cover and name.
- 📁 **Find the biggest files** on the drive in one list, or only packages,
  disk images, videos or saves.
- 🧹 **Clean up leftovers:** installers of games that are already installed,
  unfinished transfers, big logs and crash dumps, each with the reason it is
  listed. Likely leftovers that need a look (a PS4 copy of a PS5 game, updates
  of games that are gone) are listed apart, to check one by one.
- 🕒 **Spot what you stopped playing:** sort by size, name or date, and see
  when each game was last saved.
- 🗑️ **Delete games, updates (patches) and add-ons cleanly:** they are
  uninstalled through the system, just like from the home screen, and the
  console's game database (`app.db`) is updated, so no broken tile is left. Games installed with
  [Playden](https://github.com/leolobato/playden-ps5) show by name and are
  dropped from Playden's library too.
- 📄 **Export a report:** pick one drive or all of them and save one HTML file
  with every folder and file and the space each takes, to keep or share. It
  opens in any browser.
- 📱 **Remote Management:** the same app opens in any browser on your home
  network, optionally behind a password.
- 🌐 **In 21 languages:** English, Arabic, Bengali, Chinese (Simplified and
  Traditional), French, German, Hindi, Hungarian, Indonesian, Italian, Japanese,
  Korean, Persian, Polish, Portuguese (Brazil), Russian, Spanish, Thai, Turkish
  and Vietnamese. It follows the console's language, or the language of the
  phone or PC showing it, and can be changed in Settings, Language.

![Folders, sorted by size](docs/screenshots/folders.png)

![Games, with everything each game uses](docs/screenshots/games.png)

## Get started

You need a jailbroken PS5.

### Recommended: Payload Manager (automatic updates)

1. Set up [Payload Manager](https://github.com/itsPLK/ps5-payload-manager) on
   your PS5.
2. Find **Disk Space Analyzer** in its catalog (category **Files & Saves**)
   and install it. Turn on autoload to have it start after every restart.
3. Open the **Media** section on the PS5 home screen and start
   **Disk Space Analyzer**.

When a newer version is out, the app offers in-app updates. 
Payload Manager downloads and starts the new version.

### Manual: send the payload yourself (no automatic updates)

1. Download `disk-space-analyzer.elf` from the
   [Releases](../../releases) page.
2. Send it to your console's ELF loader (port 9021).
3. Open the **Media** section on the PS5 home screen and start
   **Disk Space Analyzer**.

The app runs until you restart the console. After a restart, send the file
again. The Media tile stays installed. This copy is not updated in the app: to
get a new version, download it from Releases and send it again.

### Use it from your phone or PC

To use it from your phone or PC, turn on **Remote Management** in Settings on
the PS5 (it is off by default). Then open the address shown at the bottom of the
home screen or in Settings, such as `http://192.168.1.20:8833/`.

To keep others on your network out, turn on **Password** under Remote
Management in Settings on the PS5 (it shows once Remote Management is on) and
type a password. Settings shows it on the PS5. A phone or PC asks for it once,
and its browser stays signed in after that. Changing the password signs every
device out. The PS5 itself never asks for it. The app is served over plain
HTTP, so the password keeps out people on your network who don't know it, but
it is not encrypted on the way.

## Build from source

Works on macOS and Ubuntu. Needs `cmake`, `curl`, `make` (and `python3` for
`make test`); `make toolchain` gets the rest:

- **LLVM** (clang, lld, llvm tools): Homebrew's `llvm@<version>` and `lld` on
  macOS. On Ubuntu, the apt.llvm.org packages are downloaded, checked and
  unpacked into `.toolchain` (no sudo, nothing installed system-wide).
- **PS5 payload SDK** with SDL2, libcurl and OpenSSL (~700 MB), into `.toolchain`.

Both versions are pinned in the [Makefile](Makefile) (`LLVM_VERSION`,
`PS5_PAYLOAD_SDK_VERSION`). `make toolchain` skips what is already there and
replaces only what a version change makes out of date.

```sh
make toolchain              # LLVM and the PS5 payload SDK
make package                # build dist/disk-space-analyzer.elf
make send PS5_HOST=<ps5-ip> # send it to your console
```

CI ([build.yml](.github/workflows/build.yml)) runs the same commands on Ubuntu
and caches `.toolchain` between runs, so it downloads only after a version
change.

To try the app on your computer without a PS5:

```sh
make run                    # then open http://localhost:8833/
make test                   # check the Clean Up rules on a fake console
```

On Ubuntu, both first install the libcurl and zlib development packages with
apt (`make desktop-deps`, asks for sudo once).

To try it on something that looks like a PS5 (a fake `/user` partition with
games, patches and saves, made of sparse files that take no disk space):

```sh
scripts/fake-ps5.sh         # then open the address it prints, pick "user"
```

### Translations

The English text is the key: each other language has a file
`web/i18n/<code>.json` (see the top of [web/i18n.js](web/i18n.js) for how text
is written in the code). New text is added in English only; a missing
translation shows in English until every language is filled in right before a
release. To see where each language stands:

```sh
node scripts/i18n.mjs check # missing texts, placeholders, plural forms
node scripts/i18n.mjs keys  # every text with where it is used, as JSON
```

To try uninstalls on a computer, point `DSA_CONSOLE_ROOT` at a folder laid out
like the console (`user/app`, `user/patch`, `user/data/homebrew`,
`user/data/playden-games`, ...) and scan its `user` folder. An uninstall then
removes the title's folders, as the console would.

## Credits

- Media tile approach from
  [ps5-web-file-manager](https://github.com/owendswang/ps5-web-file-manager).
- Uninstall through the system and Playden's file formats from
  [playden-ps5](https://github.com/leolobato/playden-ps5) and
  [prospero-disk](https://github.com/leolobato/prospero-disk).
- Full-screen browser from
  [ps5-web-browser-fullscreen](https://github.com/owendswang/ps5-web-browser-fullscreen)
  by owendswang (GPLv3). It is built into the payload with the embed patch
  and glue code from ps5-web-file-manager. A copy lives in
  `vendor/browser-fullscreen`; see [vendor/README.md](vendor/README.md) for
  the version and how to update it.
- Fonts: [Lato](https://www.latofonts.com/), and [Noto Sans Devanagari](https://github.com/notofonts/devanagari) and [Noto Sans Bengali](https://github.com/notofonts/bengali) for Hindi and Bengali (SIL Open Font License).

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
