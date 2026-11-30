# PS5 payload development notes

Notes for building PS5 payloads that serve something over the network (a web
UI, an API, a file server). Each section is one problem, why it happens, and
how to deal with it.

## Contents

- [Rest mode: the payload survives, its listening socket does not](#rest-mode-the-payload-survives-its-listening-socket-does-not)
  - [Symptom](#symptom)
  - [Cause](#cause)
  - [Fix: notice the wake and open the port again](#fix-notice-the-wake-and-open-the-port-again)
  - [Also reset whatever ran "once per start"](#also-reset-whatever-ran-once-per-start)
  - [Testing without rest mode](#testing-without-rest-mode)
- [Offline screen when the payload is not running](#offline-screen-when-the-payload-is-not-running)
  - [Symptom](#symptom-1)
  - [Cause](#cause-1)
  - [Fix: keep the page in the HTML5 application cache](#fix-keep-the-page-in-the-html5-application-cache)
- [A page cannot start the payload](#a-page-cannot-start-the-payload)
- [Sending an ELF and reading its output](#sending-an-elf-and-reading-its-output)
- [Process name: at most 19 characters, ending in `.elf`](#process-name-at-most-19-characters-ending-in-elf)
  - [Symptom](#symptom-2)
  - [Cause](#cause-2)
  - [Fix](#fix)
  - [Renaming the process](#renaming-the-process)
- [Publishing: add the payload to the mirror](#publishing-add-the-payload-to-the-mirror)
- [Updates through Payload Manager](#updates-through-payload-manager)
  - [Why through Payload Manager](#why-through-payload-manager)
  - [What the user sees](#what-the-user-sees)
  - [One slot, two Update buttons](#one-slot-two-update-buttons)
  - [When the app checks](#when-the-app-checks)
  - [Installing](#installing)
  - [Testing](#testing)
- [Full screen browser](#full-screen-browser)
  - [Flows at a glance](#flows-at-a-glance)
  - [First start: "Use full screen?"](#first-start-use-full-screen)
  - [Every start](#every-start)
  - [From Settings](#from-settings)
  - [Firmwares without full screen](#firmwares-without-full-screen)
  - [How the patch works](#how-the-patch-works)
- [Settings: a file in the app's data folder](#settings-a-file-in-the-apps-data-folder)
  - [Remote Management password](#remote-management-password)
- [Keep data from outside the app up to date](#keep-data-from-outside-the-app-up-to-date)
- [Logs: one file per day](#logs-one-file-per-day)
- [Home screen tile with the app icon (Media)](#home-screen-tile-with-the-app-icon-media)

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
  bookmark) while the payload is not running shows "`<App Name>` is
  not running" and how to start it (from the payload manager, or by sending
  the ELF to the loader on port 9021), not the browser's "Can't connect to
  the internet" page.
- **Opens by itself:** the screen checks every 2 s and loads the app once the
  payload answers.

### Symptom

This usually happens when the user opens the app from its application tile
(Media tab on the home screen) while the payload is not running, for example
after a reboot. The tile only opens `http://127.0.0.1:<port>/` in the browser
(see [Home screen tile](#home-screen-tile-with-the-app-icon-media)). Without
the payload, nothing listens on the port, so the PS5 browser shows its own
network error page. The user gets no hint about what to do.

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

## Updates through Payload Manager

What this project does about it:

- **Green Update button on Home:** when Payload Manager's catalog has a newer
  version, Home shows a green **Update** button in the top right corner, left
  of Settings. "Update to vX" is also first in the Options menu.
- **One button to update:** Payload Manager downloads the new version and
  starts it. The page shows a spinner and reloads into the new version.
- **Yellow Update button:** when Payload Manager is running but cannot update
  this copy (API turned off, too old, or this copy not from its catalog), Home
  shows a yellow **Update** button in the same place. Its dialog says why, and
  what to do.
- **Check for updates in About:** checks right away, with a fresh catalog,
  and says what it found. If Payload Manager could not be asked, it says why.
- **Release notes:** the update dialog lists what changed in each version
  between this one and the new one.

### Why through Payload Manager

Payload Manager keeps the file that autoload and its own list start. If the
app downloaded the new ELF itself, Payload Manager would still start the old
file after the next reboot. Updating through Payload Manager's
[payload API](https://github.com/itsPLK/ps5-payload-manager/blob/feat/payload-api/PAYLOAD_API.md)
replaces that file, so the new version is the one that starts from then on.

Only the payload's own server calls the API
([src/update/payload_manager.cpp](../src/update/payload_manager.cpp), at
`127.0.0.1:8084/api/v1/`). Payload Manager rejects requests with an `Origin`
or `Referer` from another site, and a page served on another port counts as
another site. So the page calls `/api/update` on this payload, and the payload
calls Payload Manager.

### What the user sees

A check calls `GET /api/v1/info`, then
`GET /api/v1/status?id=ps5-disk-space-analyzer`. It then picks the newest
copy with `kind: "repo"` and `updatable: true`. `/info` answers even when the
API is turned off, so the app can tell "turned off" from "not running".

| Payload Manager | `pldmgr` in `/api/update` | Home | About › Check for updates |
| :--- | :--- | :--- | :--- |
| Not running | `down` | Nothing | "Payload Manager did not answer. Is it running?" |
| Too old (no `/api/v1/info`) | `no_api` | Yellow **Update** button | Same dialog as the yellow button |
| API turned off | `off` | Yellow **Update** button | Same dialog as the yellow button |
| API on, this copy not from its catalog | `ok`, `unmanaged: true` | Yellow **Update** button | Same dialog as the yellow button |
| API on, catalog copy, up to date | `ok` | Nothing | "vX is the latest version." |
| API on, catalog copy, newer version | `ok` | Green **Update** button | Update dialog with release notes |

### One slot, two Update buttons

The green and the yellow Update buttons are swappable: they share one slot,
first in Home's top right row, and at most one of them shows. Earlier, a newer
version showed as a full-width card above the storage cards. That card is gone:
the green button replaces it.

- **Same look:** both are filled pills with dark text and an icon (download
  arrow for green, warning sign for yellow). Focused, both get the white ring
  like any other button. The styles are `.home-btn.good` and `.home-btn.warn`
  in [web/app.css](../web/app.css).
- **Defined once, shown by state:** both are entries of `HOME_BTNS['-3']` in
  [web/app.js](../web/app.js). `homeRow()` keeps the green one only when
  `updateReady()` and the yellow one only when `updatesOff()` (both in
  [web/update.js](../web/update.js)). The two states exclude each other: a copy
  Payload Manager cannot update never has an update ready.
- **Focus stays put:** the slot is first in its row, so when a check makes it
  appear or disappear, `loadUpdate()` shifts `S.hbtn` by one. The button the
  user had focused stays focused.
- **Navigation:** the slot is part of the top row, so Up from the storage
  cards reaches it like Settings and About. No focus value of its own.

To add a third state (for example "installing"), add one more entry to
`HOME_BTNS['-3']` with its own class and condition in `homeRow()`. Keep the
conditions exclusive, so the slot never holds two buttons.

The yellow button's dialog (`explainUpdatesOff()` in
[web/update.js](../web/update.js)) starts with "In-app updates are disabled.",
then gives the reason, and links to Payload Manager:

| Reason | Second line |
| :--- | :--- |
| API turned off | "Payload Manager's API is turned off. Turn it on in Payload Manager's settings." |
| Too old | "This Payload Manager version cannot update apps. Update Payload Manager." |
| Not from its catalog | "To enable them, install the **`<App Name>`** payload from the Payload Manager catalog." |

"Not from its catalog" means the copy was sent to the ELF loader, uploaded by
hand, or installed from a source that was removed later. With the API turned
off, Payload Manager cannot list its copies, so the app cannot tell whether
this copy came from the catalog. Turning the API on answers that at the next
check.

When Payload Manager is not running, Home shows nothing: the app may be loaded
through the ELF loader by someone who doesn't use Payload Manager at all.

Each case also writes one line to the log (see "Logs" below), starting with
`update:`. For example, `update: Payload Manager's API is turned off, no
updates`.

### When the app checks

- **On open, and each time the app is brought back** (PS button, then the
  app: `visibilitychange`, `focus`, `pageshow`). The page calls
  `/api/update?check=1`. The server skips the check if the last one is less
  than 60 s old.
- **Fresh catalog at most every 10 minutes** for these checks (`refresh=1`).
  Payload Manager asks payloads not to refresh on every start, and limits
  refreshes to one every 2 minutes. Otherwise it uses its cached catalog,
  which it downloads again once it is 3 hours old.
- **Check for updates in About** always asks for a fresh catalog
  (`?check=manual`).
- **On its own:** an hour after a check that worked, 5 minutes after one that
  failed.

The timings are in [src/update/update.cpp](../src/update/update.cpp).

### Installing

1. Green Update button (or Options menu): the dialog "Update to vX?" shows the release
   notes, read from GitHub's releases API (up to 10 versions).
2. The page calls `POST /api/update/install`. The server then:
   1. Looks up the slot again, because the slot key can change while the app
      runs (reinstalled from elsewhere).
   2. Calls `POST /api/v1/update?slot=…` and waits for the download.
   3. Refuses a version that is not newer: starting it would replace this copy
      with an older one.
   4. Calls `POST /api/v1/launch?slot=…`, then stops itself right away. The
      new copy finds an older one by thread name, which can miss. If it
      missed, it would take the next port instead of ours.
3. The page shows the updating screen (spinner, then "downloading",
   "starting", "restarting"). It polls `/api/update` every 400 ms, then waits
   up to 60 s for `/api/info` to report a new version, and reloads.

If something fails:

- **The update fails:** the dialog "Update failed" shows Payload Manager's
  error (`ErrorText()`: `busy`, `api_disabled`, `download_failed`, …). The
  green Update button stays, so the user can try again.
- **The new version does not answer within 60 s:** the page says to start
  the app from Payload Manager.

### Testing

- `DSA_PLDMGR=host:port` points the app at another Payload Manager, or at a
  fake one. For example, a small server whose `/api/v1/info` returns
  `"enabled": false`, or 404.
- `cmake -DAPP_VERSION=1.0.0 …` builds an "older" version, so a real update
  can be tried on the console.

## Full screen browser

The PS5 browser opens pages in a window with its own bar. It has no setting
for full screen, so the payload patches the browser's layout code in ShellUI's
memory. The patch only lasts until the console reboots.

### Flows at a glance

| Situation | What happens |
| --- | --- |
| First start, supported firmware | The app asks "Use full screen?". |
| Start with Full screen on, browser windowed | The app switches to full screen on its own, once per run. |
| Full screen changed in Settings | The browser closes, is patched or restored, and opens again. |
| Wake from rest mode | The browser opens windowed, so the app switches once more. |
| Reboot | The patch is gone. The next start switches again. |
| Firmware without support | Full screen is locked off in Settings, with the reason. The app never switches or asks. |
| Firmware update to one without support | The payload turns Full screen off in `settings.json` when it starts, then as above. |

### First start: "Use full screen?"

1. The page loads its settings and `/api/info`. It shows "Use full screen?"
   with "Not now" and "Full screen" only when all of these hold:
   - it runs on a PS5 and the browser is windowed,
   - the firmware is supported (see below),
   - Full screen is off and `fullscreenAsked` is not set.
2. Either answer saves `fullscreenAsked: true` in `settings.json`. Settings
   does not show this key. It is saved only after an answer, so a browser
   closed on the question asks again next time.
3. "Full screen" turns the setting on, and the switch starts.
4. The browser closes and opens again full screen. The question is not shown
   again.

### Every start

- If Full screen is on, the firmware is supported and the browser is windowed,
  the page asks for the switch with `auto=1`.
- The payload runs an automatic switch at most once per run, so a patch that
  fails does not reopen the browser in a loop.
- Waking from rest mode opens the browser windowed again, so a wake allows one
  more automatic switch (see the rest mode section).
- A reboot undoes the patch: the next start switches again.

### From Settings

- The Full screen switch is shown on a PS5 only.
- Changing it saves the setting first (the browser closes during the switch),
  then switches. The page shows "Switching to full screen…" or "Switching back
  to a window…".
- Turning it off puts the normal window back.

### Firmwares without full screen

The patch is known to work only on firmwares it has offsets built in for:
`reference_profiles` (Hermes) and `jsc_reference_profiles` (JavaScriptCore) in
the submodule, 2.20 to 13.60 in v0.1b. The app reads those tables, so updating
the submodule updates the list; nothing in the app needs a firmware number.
The patch can also look for offsets on its own on other firmwares, but that is
untested, so the app does not offer it there.

- `/api/info` returns `fullscreen: {supported, firmware, newest}` on a PS5,
  for example `{"supported":false,"firmware":"14.00","newest":"13.60"}`. It
  comes from `BrowserPatchSupports()` and `BrowserPatchNewestFirmware()` in
  [src/browser_patch.c](../src/browser_patch.c). It is checked on every start.
- When the payload starts, `TurnOffUnsupportedFullscreen()` in
  [src/browser_layout.cpp](../src/browser_layout.cpp) saves
  `fullscreen: false` in `settings.json` if it was on, and logs it. Once per
  start is enough: the firmware only changes across a reboot, and the payload
  has to be started again after one.
- In Settings, Full screen is shown off and greyed out, with the reason:
  - firmware newer than the newest supported: "Not available on firmware
    14.00. Full screen supports firmware up to 13.60; a newer version of the
    app may add yours."
  - another firmware without offsets: "Not available on firmware X. A newer
    version of the app may add it."
- Pressing it shows the same text as a toast.
- The page does not switch on start and does not ask on the first start.
  `StartBrowserLayout()` refuses too, in case an older page asks.

**Full screen on, then a firmware update without support:**

1. The update reboots the console, which undoes the patch. The browser opens
   windowed.
2. The payload starts, sees the firmware is not supported, and changes
   `fullscreen: true` to `false` in `settings.json`.
3. The page reads Full screen as off, so it does not try the patch: no failed
   patch, no error notification.
4. Settings shows Full screen locked off, with the reason.
5. An app update that adds offsets for that firmware unlocks the switch. Full
   screen stays off until the user turns it on again.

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
- **Private keys:** `password` and `passwordToken` (the Remote Management password, below)
  are in the file but never in `/api/settings`, which every device can read.
- On a computer, settings are kept for that run only.

Code: [src/settings.cpp](../src/settings.cpp).

### Remote Management password

A password set in Settings, Remote Management, keeps other devices out until
they type it. The PS5 itself is never asked for it. Its card shows only while
Remote Management is on, and `/api/password` sets one only then (409
otherwise): with Remote Management off, no other device gets in anyway.

- **Only the PS5 sets it and sees it:** `/api/password` (POST `password=`, empty
  turns it off) answers only the console, and `/api/info` includes `password`
  only for the console, so Settings and the status bar can show it.
- **Typed once per device:** `/api/login` checks it and sets an `HttpOnly`,
  `SameSite=Strict` cookie that holds `passwordToken`, 128 random bits. It lasts
  400 days, the longest browsers keep a cookie. Every `/api/info`, sent each time
  the page opens, sets it again for another 400 days. So a device that keeps
  using the app stays signed in for good.
- **A new password makes a new token**, so every device is signed out.
- **Log out** (home, top right) shows only on another device while a password
  is set (`locked` in `/api/info`). `/api/logout` takes that one device's
  cookie off; the others stay signed in. The cookie is `HttpOnly`, so only the
  server can remove it.
- **Only `/api/` is locked.** The page's own files hold no data, and the page has
  to load to show the password prompt. A 401 from any call shows that prompt
  (`needPassword()` in [web/app.js](../web/app.js)).
- **Guessing is slow:** a wrong password takes 1 s to answer, one guess at a
  time.
- **Plain HTTP:** the password crosses the network unencrypted. It keeps out
  others on the network, and does not protect against someone who can read
  the network's traffic.

Code: [src/password.cpp](../src/password.cpp).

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
