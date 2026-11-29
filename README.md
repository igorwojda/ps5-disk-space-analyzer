# Disk Space Analyzer for PS5

**Running out of space on your PS5? Find out where it went.**

The PS5 storage screen lumps a lot of data under "Other", and that "Other" can
take up a big part of your drive with no way to see what is in it. Disk Space
Analyzer is a handy PS5 utility that shows which games and folders are taking
up space, so you can choose what to remove.

![Choose a storage to scan](docs/screenshots/home.png)

## What you can do

- 🔍 **Scan any drive:** internal storage, M.2 expansion or a USB drive.
- 📊 **See where the space goes:** folders sorted by size, next to a colour chart
  that shows the biggest items at a glance.
- 🎮 **Check each game's real size:** the game, its updates, add-ons, saves,
  screenshots, clips and downloads, all added up in one place, with the game's
  cover and name.
- 📁 **Find the biggest files** on the drive in one list.
- 🗑️ **Keep the console's records in sync:** deleting a game uninstalls it
  through the system, just like deleting it from the home screen. The console's
  game database (`app.db`) is updated too, so no broken tile is left in your
  library. The game's update and add-ons are removed with it; saves are kept.
  Deleting only a game's update or add-ons uninstalls them through the system
  too, and the game stays.
- 🛡️ **Game saves are protected:** save folders can't be selected, moved or
  deleted, and deleting a folder keeps any saves inside it. To delete saves,
  turn off **Protect game saves** in Settings.
- 🪟 **Playden support:** games installed with
  [Playden](https://github.com/leolobato/playden-ps5) appear by name in the
  Games tab. Deleting one also removes its PS5 title and tells Playden to drop
  it from its library, so Playden never shows it as missing. Saves are kept.
- 📄 **Export a report:** pick one drive or all of them and save one HTML file
  with every folder and file and the space each takes, to keep or share. It
  opens in any browser.
- 🖥️ **Full screen on the PS5:** turn on Full screen in Settings and the
  app switches the console's browser to full screen whenever it opens. Turn
  it off to get the browser's normal window back.
- ⬆️ **Updates in one click:** each time you open the app or come back to it,
  it checks GitHub for a new version and shows an **Update** card above the
  storages. The app downloads the newest version, hands it to the ELF loader
  (port 9021) and reopens running it.
- 📱 **Use your phone or PC:** the same app opens in any browser on your home
  network.

![Folders, sorted by size](docs/screenshots/folders.png)

![Biggest files on the drive](docs/screenshots/biggest-files.png)

![Games, with everything each game uses](docs/screenshots/games.png)

## Get started

You need a jailbroken PS5 with an ELF loader.

1. Download `disk-space-analyzer.elf` from the
   [Releases](../../releases) page.
2. Send it to your console's ELF loader (port 9021).
3. Open the **Media** section on the PS5 home screen and start
   **Disk Space Analyzer**.

The app runs until you restart the console. After a restart, send the file
again (or add it to your autoload). The Media tile stays installed.

**Update** replaces the running copy only: if you autoload the app, put the new
`.elf` in your autoload folder too, or it starts the old version after a restart.

To use it from your phone or PC, open the **Remote Management** address shown
at the bottom of the home screen or in Settings, such as `http://192.168.1.20:8833/`. To keep other
devices out, turn off Remote Management in Settings on the PS5.

## Build from source

Needs `cmake`, `clang` and `lld` (and libcurl for `make run`; macOS has it). On
macOS: `brew install llvm lld cmake`.

```sh
git submodule update --init # fetch vendor/browser-fullscreen
make toolchain              # download the PS5 payload SDK (once, ~700 MB)
make package                # build dist/disk-space-analyzer.elf
make send PS5_HOST=<ps5-ip> # send it to your console
```

To try the app on your computer without a PS5:

```sh
make run                    # then open http://localhost:8833/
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
  and glue code from ps5-web-file-manager.
- Font: [Lato](https://www.latofonts.com/) (SIL Open Font License).

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
