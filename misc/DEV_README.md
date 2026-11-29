# PS5 payload development notes

Notes for building PS5 payloads that serve something over the network (a web
UI, an API, a file server). Each section is one problem, why it happens, and
how to deal with it.

## Rest mode: the payload survives, its listening socket does not

What this project does about it:

- **Works after rest mode:** on a wake the server opens its port again, the
  same port, so the Media tile and bookmarks still work (see the fix below).
- **Stays in full screen:** a wake allows one more automatic full screen
  switch, because the browser opens in a window again after rest (see "Also
  reset whatever ran once per start" below, and the full screen section).
- **Updates reach your autoload:** rest mode keeps the running (updated) copy,
  but a reboot starts the copy your loader stored. The updater replaces those
  copies too, so the new version still runs after a reboot (see the self-update
  section).

### Symptom

After the console wakes from rest mode, the payload's port stops answering.
A web UI opened from a tile shows its "not running" or offline screen (or the
browser's network error). Sending the ELF again fixes it until the next rest.

### Cause

Rest mode does not kill the payload process. It keeps running, but the
listening socket it opened at start is dead after the wake: a blocking
`accept()` waits forever and never returns an error. So the process is alive
and holds the port, but nothing is served.

How to tell: send the ELF again. If the new copy finds an older instance by
name and stops it, the old process survived the rest (here the log said
`stopping older instance 91`).

### Fix: notice the wake and open the port again

1. Never block in `accept()` with no timeout. `poll()` the listening socket
   with a short timeout (200 ms) so the loop runs regularly.
2. On each pass, read both clocks, `CLOCK_MONOTONIC` and `CLOCK_REALTIME`, and
   compare them with the previous pass:
   - the monotonic clock jumped by more than 10 s, or
   - the wall clock moved more than 10 s further than the monotonic clock.

   Either one means the process was frozen, so the console slept. Check both:
   on some firmware (13.60, per ps5upload) the monotonic clock stops during
   rest, so only the wall clock shows the gap.
3. On a wake, close the old socket and open a new one on the **same port**.
   Tiles, bookmarks and other devices keep the old port in their URL.
4. As a fallback, also open the port again when `poll()` reports
   `POLLERR`/`POLLHUP`/`POLLNVAL`, or `accept()` keeps failing, for 5 s in a
   row. Don't count `EMFILE`, `ENFILE`, `ENOBUFS` or `ENOMEM`: those mean the
   system is busy, and a new socket would not help.
5. If `bind()` fails (the port is still held), retry every 5 s instead of
   giving up. Log the first failure and then only once a minute.
6. Never leave the accept loop on an unexpected `errno`. Back off briefly
   (50 ms) and continue.

Setting the system clock by hand looks like a wake, and causes one harmless
reopen.

Examples:
- `Serve()` in [src/http.cpp](../src/http.cpp) (this project).
- `payload/src/webui_server.c` in
  [ps5upload](https://github.com/phantomptr/ps5upload), which does the same
  and also reopens when the console's IP address changes.

The SDK's suspend notifications (`sceSystemServiceEnableSuspendNotification`
and similar) are meant for apps and daemons, not ELF-loader payloads. A
payload that registers for them and then answers late could stall the
console's own suspend. Watching the clocks needs no system support.

### Also reset whatever ran "once per start"

Rest mode can reset state in other processes that your payload changed. The
socket fix alone is not enough if the payload has one-shot logic that assumes
"done once since start means still done".

Example from this project: the browser full-screen patch is applied
automatically once per payload run, so a failed patch cannot reopen the
browser in a loop. After rest, the browser opens in a window again, but the
"already done" flag was still set, so the app stayed windowed.

Fix: let the server loop call a hook on wake (`Serve(port, handler,
on_resume)`), and have the hook reset each such flag. This keeps the loop
guard (at most one automatic try per wake) and repairs the state.

When adding a feature that patches or launches something outside the payload
(ShellUI, the browser, other processes), ask: is it still in place after
rest? If not, reset it on wake.

### Testing without rest mode

On a desktop build, freezing the process for longer than the gap threshold
behaves like a rest:

```sh
./build-desktop/disk-space-analyzer --port 18833 &
P=$!
curl -s -o /dev/null -w "%{http_code}\n" localhost:18833/api/info  # 200
kill -STOP $P; sleep 12; kill -CONT $P
curl -s -o /dev/null -w "%{http_code}\n" localhost:18833/api/info  # still 200
kill $P
```

The log should show `resumed (clock gap ... ms); reopening port ...` and then
`listening on port ... again`. On macOS the monotonic clock keeps running
while the process is stopped, so this tests the monotonic check. The
wall-clock check only matters on the console.

On the console, test it for real: rest for at least 15 s, wake, then open
the tile.

## A page cannot start the payload

When the payload is not running (after a reboot), a cached page cannot start
it. The ELF loader (port 9021) expects the raw ELF bytes from the first byte
of a TCP connection, and a browser can only send HTTP, which starts with
headers. Also, the browser has no copy of the ELF. The offline screen can only
tell the user how to start the payload, and reload once it answers.

To have it start without user action after a reboot, use an autoload or a
payload manager.

## Sending an ELF and reading its output

`socat` is not installed on macOS by default; `nc` works:

```sh
nc -w 5 <ps5-ip> 9021 < dist/app.elf
```

While the connection is open, the loader sends back the payload's
stdout/stderr, so the start-up log (version, port, "stopping older
instance") shows up in the terminal.

## Self-update: replace the copies that start at boot

Sending the new ELF to the loader only replaces the running copy. Loaders that
start payloads at boot keep their own stored copy, so after a restart the old
version comes back. An updater has to replace those copies too.

### Where copies live

| Loader | Where | Boot list names |
|---|---|---|
| Payload Manager (itsPLK) 0.6+ | `/data/pldmgr/payloads/{repo,local}/<slot>/<file>` + `meta.json` | slots (`repo/<id>@<hash>`, `local/<key>`) in `/data/pldmgr/autoload.txt` |
| Payload Manager before 0.6 | files below `/data/pldmgr/payloads`, no `meta.json` | file names |
| ps5_autoloader | `/data/ps5_autoloader`, `/mnt/<drive>/ps5_autoloader` | file names in its `autoload.txt` |
| etaHEN | `/data/etaHEN/payloads` | file names |

### Payload Manager's catalog

Payload Manager installs payloads from its catalog,
`https://itsplk.github.io/ps5-payloads-mirror/payloads_v2.json`. To check
whether your app is listed, search that file for its name. An entry gives the
file name it is stored under (`<name>_v<version>.elf`), its `version` and
`checksum`, and `source_direct` (your own release file).

The file the catalog serves comes from itsPLK's mirror, but it is the same
bytes as your GitHub release file (same SHA-256). So matching by checksum also
finds copies installed from the catalog. The mirror updates on its own
schedule, often after your release. Don't rely on it having your new version.

The slot key (`repo/<id>@<hash>`) holds no version and stays the same across
updates, so the autoload entry keeps pointing at the slot. Only the file name
and `meta.json` carry the version.

### Rules

1. **Only replace your own releases, byte for byte.** Match each file's size,
   then its SHA-256, against the checksums GitHub lists for your older releases
   (the releases API gives a `digest` for each asset). This never touches a
   user's own build, another payload, or a newer copy. Match every older
   release, not only the running one: a copy can be several versions behind.
2. **Check the download first.** Compare the downloaded file's SHA-256 with
   the `digest` GitHub lists for it before writing it anywhere.
3. **Write atomically.** Write `<file>.update` next to the file, `fsync` it,
   then `rename` it over the old one, so a failure halfway leaves the old file
   whole.
4. **Keep file names where the boot list names files.** That covers
   autoloader folders, etaHEN, and Payload Manager before 0.6. A renamed file
   is no longer started.
5. **For Payload Manager slots, also update `meta.json`.** Payload Manager
   reads the version, checksum and file name from it, not from the file.
   Left as it was, it shows the old version and offers an "Update" to what is
   already installed. (It checks the checksum only when it downloads, not when
   it starts a payload, so the new bytes still start at boot.)
   - Set `version` (keep a leading `v` if it had one), `checksum`, and `url` /
     `source_direct` to the new release's file. Change only fields that
     already exist, and escape the values so the JSON stays valid.
   - If the file name carries the old version (catalog installs are named
     like `<name>_v1.0.0.elf`), rename the file to the new version and update
     `filename` and `payload_path`. Skip the rename when `autoload.txt` names
     the file by path, or a file with the new name exists.
   - If writing `meta.json` fails, rename the file back. A slot whose
     `meta.json` names a missing file won't start.
6. **Don't use Payload Manager's HTTP API for this.** `/repository_install`
   installs from Payload Manager's catalog (itsPLK's mirror), which lags your
   releases. `/manage:upload` creates a "local" slot with a new key, so the
   autoload entry stops pointing at it. It also needs Payload Manager running.

Examples: `ReplaceCopiesOnDisk()` in [src/update.cpp](../src/update.cpp) (this
project) and `helper_copies_api.rs` in
[ps5upload](https://github.com/phantomptr/ps5upload).

### Testing on a computer

Build an older version (`-DAPP_VERSION=<an older tag>`) and lay out a fake
console folder: a Payload Manager slot holding an older release file with a
`meta.json`, an `autoload.txt`, and an autoloader folder. Then run with
`DSA_CONSOLE_ROOT=<folder>` and `DSA_LOADER=127.0.0.1:<port>`, with
`nc -l <port> > out.elf` standing in for the loader. Start the update from the
app, then check the files' checksums, the names, and that `meta.json` still
parses.

## Full screen browser

The PS5 browser opens pages in a window with its own bar. It has no setting
for full screen, so the payload patches the browser's layout code in ShellUI's
memory.

### How the patch works

- The patch is
  [ps5-web-browser-fullscreen](https://github.com/owendswang/ps5-web-browser-fullscreen)
  (submodule `vendor/browser-fullscreen`), compiled into the payload the same
  way ps5-web-file-manager does it. The build copies its sources and applies
  `patches/browser-fullscreen-embed.patch`, which moves its large static tables
  to a workspace that is mapped only while a patch runs.
- `BrowserPatch()` in [src/browser_patch.c](../src/browser_patch.c) runs the
  upstream `main()` with its output turned off. Its diagnostics and cache go to
  `/data/web-browser-fullscreen.ini`. Failures show a system notification.
- The patch only changes how the browser opens **next** time. So
  `StartBrowserLayout()` in [src/browser_layout.cpp](../src/browser_layout.cpp)
  does it on its own thread with a 2 MB stack:
  1. Wait 250 ms, so the HTTP response reaches the page first.
  2. Go to the home screen (`sceShellUIUtilLaunchByUri`), which closes the
     browser.
  3. Patch, with `SIGCHLD` set back to default: the patch waits on ShellUI with
     `ptrace` and `waitpid`.
  4. Open the browser again on `http://127.0.0.1:<port>/`, even when a step
     failed, so the user is not left on the home screen.
- The page asks for it with `POST /api/browser-layout?full=1|0[&auto=1]`.
- The page tells whether it is full screen by its size: the patched browser
  gives it the whole 1920x1080 screen (`browserFullscreen()` in
  [web/app.js](../web/app.js)).

### When it runs

- **On start:** if the Full screen setting is on and the browser is windowed,
  the page asks for the switch with `auto=1`. The payload runs an automatic
  switch at most once per run, so a patch that fails does not reopen the
  browser in a loop. Waking from rest mode opens the browser windowed again, so
  it allows one more (see the rest mode section).
- **From Settings:** changing Full screen saves the setting first (the browser
  closes during the switch), then switches. Turning it off puts the normal
  window back.

### First start

1. The page loads its settings. If it runs on a PS5, the browser is windowed,
   Full screen is off and `fullscreenAsked` is not set, it shows "Use full
   screen?" with "Not now" and "Full screen".
2. Either answer saves `fullscreenAsked: true` in `settings.json`. Settings
   does not show this key. It is saved only after an answer, so a browser closed
   on the question asks again next time.
3. "Full screen" turns the setting on, and the switch starts.
4. The browser closes and opens again full screen. The question is not shown
   again.

## Settings: a file in the app's data folder

Settings live in one file the payload owns:
`/data/disk-space-analyzer/settings.json`, a flat JSON object.

- **Why not the browser's `localStorage`:** a phone and the PS5 browser each
  keep their own, and a user cannot easily clear it on the console. One file
  is shared by every device that opens the app, and the user can delete it (FTP,
  a file manager) to bring back the defaults.
- **Read on every call, written on every change.** Nothing is cached, so
  deleting or editing the file takes effect at once, without a restart. A
  missing or broken file means every setting is at its default.
- **Written atomically:** to `settings.json.tmp`, then `rename` over the old
  file, so a crash never leaves half a file.
- **Only known keys are saved.** `SettingValue()` in [src/api.cpp](../src/api.cpp)
  lists each key and the values it accepts. Remote Management has its own route
  (`/api/remote`), which only the PS5 may use.
- **Moved from older builds:** builds that used `localStorage` are moved into the
  file once (`moveOldSettings()` in [web/app.js](../web/app.js)), unless the
  file already has a value.
- On a computer, settings are kept for that run only.

Code: [src/settings.cpp](../src/settings.cpp).

## Logs: one file per day

The payload logs to `/data/disk-space-analyzer/log/YYYY-MM-DD.log`, in the same
app data folder, so the user can find and delete them with settings.

- At midnight the next line starts that day's file.
- `LogOpen()` at start removes files older than 10 days, so the folder does not
  grow without limit.
- Each line is flushed at once, so the last line before a crash is kept.
- It also removes the single log files of older builds.

To see logs live, read the ELF loader's output instead (see "Sending an ELF and
reading its output").

Code: `LogOpen()` and `Log()` in [src/system.cpp](../src/system.cpp).

## Home screen tile with the app icon (Media)

At each start, `InstallLauncher()` in [src/launcher.cpp](../src/launcher.cpp)
adds a tile to the Media tab that opens the UI in the browser. It uses the same
mechanism as ps5-web-file-manager.

- **The title:** `/user/app/DSAN00002/sce_sys/param.json` with
  `applicationCategoryType: 65536` (Media) and
  `deeplinkUri: http://127.0.0.1:<port>/`. Opening the tile opens that URL in
  the browser. Nothing is installed outside `/user/app`.
- **The icon:** [assets/icon.png](../assets/icon.png) (512x512 PNG) is built
  into the ELF as `/icon0.png` (asset list in [CMakeLists.txt](../CMakeLists.txt))
  and written to `sce_sys/icon0.png`.
- **Registered only when something changed:** if `param.json` matches (same
  port) and `icon0.png` has the built-in icon's size, it skips the install. So
  a new icon must have a different file size, or the tile keeps the old one.
- **Registering:** the install-title-dir function of `libSceAppInstUtil.sprx`,
  resolved by NID `Wudg3Xe3heE`, falling back to `sceAppInstUtilAppInstallAll`.
- **Old tiles:** title IDs of earlier builds (`DSKA00001`, `DSAN00001`,
  `SSAN00001`) are uninstalled when found.
- The app's own title ID (`OWN_TITLE_ID`) is never offered for deletion in the
  app.

If the tile fails, the start-up notification says so and gives the LAN URL
instead.
