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

The app's screens support system software 3.00 and newer. For 3.00 to 5.50 they
were checked in a browser engine of the same level (WebKit of Safari 14.0), not on
a console with that system software.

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

## Reporting a crash

If the app or the whole console crashes (a kernel panic), restart and run the
jailbreak, start the app once, then attach its log to a
[GitHub issue](https://github.com/igorwojda/ps5-disk-space-analyzer/issues):

- On a phone or PC (Remote Management on): open `http://<ps5-ip>:8833/api/log`
  and save the page. Its first line names the version, the install and this run.
- Or over FTP: `/data/disk-space-analyzer/log/`, the newest `YYYY-MM-DD.log`.

The log is all that is needed: it already holds the firmware, the drives,
the other payloads running and what you did before the crash.

The log names your files and folders, the payloads you run and the console's
address on your network. It holds no passwords. Look it over before you post it.

<details>
<summary>What the log holds, for whoever reads it</summary>

Every line reaches the disk before the app goes on, so it outlives a kernel
panic. A day's file stops at 16 MiB, and files older than 10 days are removed.
Each line: `YYYY-MM-DD HH:MM:SS.mmm [thread] message`. Threads: `main`, `http`,
`scan`, `games`, `names`, `delete`, `move`.

- **Startup diagnostics:** the loader can show `entered main` before the daily log opens.
  The daily log records startup stages before loading settings, checking older copies,
  finding a port, initializing the API and opening the launcher. If no new lines appear,
  include the loader output and launch time. The app cannot record failures before it runs.
- **At start:** version and build ID, `appInstallId` (a random ID made on the
  first start and kept in `/data/disk-space-analyzer/settings.json`; deleting
  that file makes a new one) and `appLaunchId` (a new random ID every start),
  firmware, console model, other payloads running
  (loaders and servers among them), CPU temperature and memory, the address of `LogOpen` (the code anchor) and, when the previous run did not stop on its own, how it ended (console
  restarted: kernel panic, freeze or power loss; or killed or crashed) and its
  last line.
- **Drives:** device, file system, size and mount flags, each time the list
  changes; each raw read of a USB drive's label.
- **Work:** what starts (scan, game count, delete, move, report) before it
  starts, and every 2 seconds the path each walk is at, so the last lines show
  where it was; the same for a delete and a move; a line before each call
  into the system (title uninstall, tile install, browser patch); the first 20
  unreadable entries of a walk, with the reason;
  CPU temperature and peak memory when a walk ends.
- **What the user did:** each screen the page shows (`ui: browse`), and each
  request that changes something, with its arguments (passwords masked) and
  whether it came from the PS5 or another device.
- **A crash in the app:** two lines, `CRASH signal <n> ... pc <pc> thread <name>`
  and `CRASH callers <caller> <caller> ...` (innermost first). A code address
  reads `LogOpen+<offset>`; a plain address (`0x8000011fc`) is in a system
  library, and the first caller is then the app function that called it. To
  name a function, build the same version (check out its tag, `make ps5`) and
  look the offset up in the unstripped ELF:

  ```sh
  base=$(llvm-nm build-ps5/disk-space-analyzer.debug.elf | awk '/ _Z7LogOpenv$/ {print $1}')
  llvm-addr2line -f -C -e build-ps5/disk-space-analyzer.debug.elf $(printf '0x%x' $((0x$base + <offset>)))
  ```

</details>

## Build from source

Needs `cmake` (and libcurl for `make run`; macOS has it). The LLVM and SDK
versions are pinned in `ps5-payload-dev-toolchain.properties`. `ps5toolchainw`
([ps5-payload-dev-toolchain](https://github.com/igorwojda/ps5-payload-dev-toolchain))
installs them once per machine into `~/.ps5-payload-sdk`, shared by every clone,
worktree and PS5 payload project. The SDK's startup code, which decides the
firmwares the payload starts on, is built from a newer SDK commit pinned in
`CMakeLists.txt` (`CRT_COMMIT`), downloaded on the first build.

```sh
make toolchain              # install the pinned PS5 payload SDK (~700 MB) and LLVM (Homebrew, or
                            # unpacked from apt.llvm.org on Ubuntu); skips what is there
make package                # build dist/disk-space-analyzer.elf
make deploy PS5_HOST=<ps5-ip> # put it on your console through Payload Manager
                            # (nothing to do when it already runs this build)
make send PS5_HOST=<ps5-ip> # or just run it (not installed) and watch its output
```

When PhantomTester runs on the console, agents share it with a lease: take it
with PhantomTester's `console_lock` and pass it, `make deploy LEASE=<lease id>`.
Both `make deploy` and `make send` refuse without one, and while PhantomTester
runs they send the ELF through its `elf_run` tool under the lease, never straight
to the ELF loader, so one agent's build never replaces the one another agent is
testing.

To try the app on your computer without a PS5:

```sh
make run                    # then open http://localhost:8833/
```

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
removes the title's folders, as the console would. Set `DSA_UNINSTALL_RESULT` to
`refuse`, `timeout` or `partial` to try a game's uninstall that goes wrong.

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
