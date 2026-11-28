# PS5 payload development notes

Notes for building PS5 payloads that serve something over the network (a web
UI, an API, a file server). Each section is one problem, why it happens, and
how to deal with it.

## Rest mode: the payload survives, its listening socket does not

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
