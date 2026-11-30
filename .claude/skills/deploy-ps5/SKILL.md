---
name: deploy-ps5
description: Build the payload and push it to the PS5 so it runs on the console. Use when asked to deploy, send, push, install or test the ELF on the PS5.
---

# Deploy to PS5

The console runs the payload from an ELF loader. There are two ways in: the **Payload Manager** HTTP API (port 8084) and raw **elfldr** (port 9021). Prefer the Payload Manager: it also replaces the copy that autoload starts at boot, so the console keeps the new build after a restart. elfldr only runs it until the next restart.

The ports the console exposes:

| Port | Service |
| ---- | ------- |
| 8084 | Payload Manager (upload, load, process list) |
| 9021 | elfldr (raw ELF over TCP) |
| 8833 | the app itself (`/api/info`) |

## Steps

1. **Set the host.** Use the console IP from memory, or ask the user for it: `PS5=<ps5-ip>`. Done when `curl -s -m 3 http://$PS5:8084/processes_list` answers. No answer means the console is off, in rest mode or not jailbroken: ask the user to wake it and run the jailbreak, then retry.

2. **Build.** `make ps5`. Done when `build-ps5/disk-space-analyzer.elf` has a fresh timestamp.

3. **Upload and load** through the Payload Manager. The version comes from `project(... VERSION X.Y.Z)` in `CMakeLists.txt`.

   ```sh
   curl -X POST -H "X-PLDMGR-Request: 1" -H "Content-Type: application/octet-stream" \
     --data-binary @build-ps5/disk-space-analyzer.elf \
     "http://$PS5:8084/manage:upload?filename=disk-space-analyzer-vX.Y.Z.elf&mode=replace"
   curl -X POST -H "X-PLDMGR-Request: 1" "http://$PS5:8084/loadpayload:local/disk-space-analyzer"
   ```

   `mode=replace` overwrites the slot `local/disk-space-analyzer`. Use `mode=new` only when that slot does not exist yet. Done when both calls succeed.

   **Fallback, port 8084 down:** send straight to elfldr. `make send` needs `socat`, which the Mac lacks, so use `nc`:

   ```sh
   nc -w 5 $PS5 9021 < build-ps5/disk-space-analyzer.elf
   ```

   Port 9021 is sometimes closed to the LAN while elfldr still runs (the Payload Manager reaches it on 127.0.0.1). Then 8084 is the only way in.

4. **Verify.** The new ELF stops the older running instance by itself. `curl http://$PS5:8833/api/info` shows the version just built. Give it a few seconds to start. Done when the version matches `CMakeLists.txt`.

## Gotchas

- **Payload Manager rejects some filenames.** `manage:upload` answers `Failed to receive or save request` for any filename containing `pldmgr`. Rename the file.
- **Deleting a slot needs POST.** `manage:delete?slot=local%2F<name>` gives 405 on GET.
- **"Can't start the application" on the console** comes from a stale jailbreak (often after rest mode), not from the build. Ask the user to reboot and run the jailbreak again before debugging anything.
