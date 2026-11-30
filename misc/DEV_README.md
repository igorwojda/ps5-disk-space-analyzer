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

## Offline screen when the payload is not running

What this project does about it:

- **Readable message instead of a network error:** opening the tile (or a
  bookmark) while the payload is not running shows "Disk Space Analyzer is
  not running" and how to load the ELF, not the browser's "Can't connect to
  the internet" page.
- **Opens by itself:** the screen checks every 2 s and loads the app once the
  payload answers.

### Symptom

Without the payload, nothing listens on the port, so the PS5 browser shows
its own network error page. The user gets no hint about what to do.

### Cause

The page and its scripts come from the payload's own HTTP server. When the
server is down, the browser has nothing to show.

### Fix: keep the page in the HTML5 application cache

The PS5 browser supports the (deprecated) HTML5 application cache, so the
page can live in the browser between runs.

1. `web/index.html` declares `<html manifest="/app.appcache">`. The browser
   keeps the page itself and the files listed in the manifest.
2. The payload builds the manifest (`AppCache()` in
   [src/api.cpp](../src/api.cpp)):
   - `CACHE:` lists the script, styles, icon and fonts.
   - `NETWORK: *` keeps every other request, including `/api/*`, live.
   - A comment holds the version and an FNV-1a hash of every built-in web
     file. Any UI change changes the manifest, so the browser fetches the
     files again. It is served with `Cache-Control: no-cache`, so the browser
     always asks for the latest manifest.
3. On start, `reachServer()` in [web/app.js](../web/app.js) calls
   `/api/info`:
   - It answers: start the app as usual.
   - No answer: show the offline screen (`renderOffline()`), then retry every
     2 s and `location.reload()` once it answers.
   - `403`: the page was opened on another device and Remote Management is
     off. The screen says to turn it on, on the PS5.
4. When a new version's files arrive (`updateready` event), the page reloads
   to use them.

Limits:

- The cache fills only on the first visit **with the payload running**. A
  console that never opened the app sees the browser error.
- With `--web <dir>` (development) `/app.appcache` returns 404, so nothing
  is cached and edits show on reload.
- The page cannot start the payload itself (next section).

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

## Process name: at most 19 characters, ending in `.elf`

### Symptom

Payload Manager's Active processes tab does not list the payload. It shows up
only with "Show all", and its name has lost the `.elf` ending.

### Cause

The kernel keeps only 19 characters of a process name (`ki_comm` is 20 bytes,
including the final zero). A longer name set with `thr_set_name` is cut off,
and the `.elf` at its end is the part that goes.

Payload Manager's default view (`is_user_daemon()` in its `src/process_mgr.c`)
lists a process only if its app ID is 0 and its name ends in `.elf`. A cut-off
name has no `.elf`, so the process is hidden. Whether the payload came from a
repository or was uploaded by hand makes no difference.

How to check: `curl http://<ps5-ip>:8084/processes_list` shows each process's
stored name and `is_daemon`, which must be `true` for the default view.

### Fix

Give the process a name of 19 characters or fewer, `.elf` included. A
compile-time check (`static_assert(sizeof(NAME) - 1 <= 19, ...)`) keeps it
from growing past that later.

### Renaming the process

A payload that stops an older running copy of itself at start (found by
name) needs the old name too after a rename, or the old copy keeps running
next to the new one:

- Keep a list of the names that published releases used, and stop processes
  with those names as well. Names that were never released don't need to be
  on it.
- Old names longer than 19 characters are stored cut off, so compare
  prefixes: a stored name of 16 or more characters that the full old name
  starts with is a match.
- Going back to a release from before the rename leaves both copies running:
  the old release doesn't know the new name. If both serve on a port, the
  second one has to pick another.

## Publishing: add the payload to the mirror

Request the payload in
[itsPLK/ps5-payloads-mirror](https://github.com/itsPLK/ps5-payloads-mirror).
It is the catalog Payload Manager (pldmgr) installs from, so every Payload
Manager user can find, install and autoload it.

Adding it is a one-time request. After that, the mirror's update bot
(`update_mirror.yml` workflow) picks up each new stable GitHub release of this
repo by itself; nothing needs to be sent to the mirror per release.

1. Check the
   [rules](https://github.com/itsPLK/ps5-payloads-mirror/blob/main/CONTRIBUTING.md):
   open source, built from source, stable (non-pre-release) GitHub releases
   with one clearly identifiable `.elf` per release, actively maintained.
2. [Open an issue](https://github.com/itsPLK/ps5-payloads-mirror/issues/new)
   with the releases page link, which release file is the payload, a one-line
   description, a category (e.g. `Files & Saves`), requirements or conflicts,
   and optionally an icon URL.

This app is already listed (`ps5-disk-space-analyzer`, category
`Files & Saves`). If a request is declined, the payload can still be offered
through a
[custom repository](https://github.com/itsPLK/ps5-payload-manager/blob/main/CUSTOM_REPOSITORIES.md).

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

## Keep data from outside the app up to date

Some screens show state the app does not own: which drives are mounted, free
space, installed games, files another app changed. That state changes without
the app knowing, so the screen must watch it itself.

- **Ask again every 2 seconds** while the screen that shows it is open. Redraw
  only when something on screen would read differently (free space moves by a
  few bytes all the time), and keep focus on the same item.
- **Watch only while needed:** stop when the screen closes or a dialog covers
  it, so nothing polls in the background for a screen nobody sees.
- **Do not trust `document.hidden`:** the console's browser can still report
  hidden after the user comes back, so a check skipped while hidden never runs
  again. Gate on the screen, not on visibility.
- **Check once on return** (`visibilitychange`, `pageshow`) instead of waiting
  for the next tick, and say what changed (a toast).
- **Leave a screen whose subject is gone:** a drive removed during a scan, or
  while its scan is on screen, sends the app Home with a toast, never into
  Browse of a drive that is not there (`driveGone()`).
- **Answer cheaply:** the route the screen polls must not wait on a long lock
  (a scan), or every poll stalls behind it.

Example: Home and the drive list (`pollStorages()` in
[web/app.js](../web/app.js), `/api/storages` in [src/api.cpp](../src/api.cpp)).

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
