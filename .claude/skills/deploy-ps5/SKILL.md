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

2. **Take your turn.** Other agents may test on the same console. When PhantomTester runs on it (`http://$PS5:9933/mcp`), call its `console_lock holder=<a name unique to you>` and keep the lease id it returns; when it says the console is in use, call it again with `wait_s=300`. Done when you hold a lease, or PhantomTester does not answer (nobody to take turns with).

3. **Deploy.** `make deploy PS5_HOST=$PS5 LEASE=<lease id>` builds the ELF, checks the lease, and uploads it through Payload Manager only when the console runs another build: `/api/info` reports `build`, the same id as `make build-id`. Another agent may have deployed its own build while you did not hold the console, so run it after every `console_lock`, before you test. It uploads as `disk-space-analyzer-vX.Y.Z.elf` into the slot `local/disk-space-analyzer` (when 8084 is down it runs the ELF through PhantomTester's `elf_run` under your lease, not installed), starts it, and waits until `/api/info` reports the new build. Done when it prints `the console runs build <id>` or `the console already runs build <id>`.

   While PhantomTester runs, `make deploy` without `LEASE` is refused, also on a free console: the agent that deploys holds the console. `FORCE=1` uploads anyway: only when the user asks, or the agent holding the console is gone. `make send` (runs the ELF without installing it and shows its output) checks the lease the same way.

   While PhantomTester runs, an ELF reaches the console only through it: `elf_run holder=<lease id>`, which `make deploy` and `make send` call for you. Never `nc` or `socat` it to elfldr on 9021: the server checks the lease, the loader does not, so a direct send replaces the build another agent is testing.

4. **Release the console** when your testing is done: PhantomTester's `console_unlock holder=<lease id>`.

### Manual steps: only when the user asks

What `make deploy` does, for when it cannot run. These skip the lease check: Payload Manager and elfldr take any upload, so another agent's build is replaced without warning. Use them only when the user asks, and after `console_lock`. The upload filename carries the last release's version (`make version RELEASE=1`):

```sh
curl -X POST -H "X-PLDMGR-Request: 1" -H "Content-Type: application/octet-stream" \
  --data-binary @build-ps5/disk-space-analyzer.elf \
  "http://$PS5:8084/manage:upload?filename=disk-space-analyzer-vX.Y.Z.elf&mode=replace"
curl -X POST -H "X-PLDMGR-Request: 1" "http://$PS5:8084/loadpayload:local/disk-space-analyzer"
```

`mode=replace` overwrites the slot `local/disk-space-analyzer`. Use `mode=new` only when that slot does not exist yet. Port 8084 down: PhantomTester's `elf_run holder=<lease id> data_base64=<the ELF, base64>` (up to 16 MiB); only when PhantomTester does not run, `nc -w 5 $PS5 9021 < build-ps5/disk-space-analyzer.elf`. Port 9021 is sometimes closed to the LAN while elfldr still runs; `elf_run` and Payload Manager reach it on 127.0.0.1, so they still work.

## Gotchas

- **Payload Manager rejects some filenames.** `manage:upload` answers `Failed to receive or save request` for any filename containing `pldmgr`. Rename the file.
- **Deleting a slot needs POST.** `manage:delete?slot=local%2F<name>` gives 405 on GET.
- **"Can't start the application" on the console** comes from a stale jailbreak (often after rest mode), not from the build. Ask the user to reboot and run the jailbreak again before debugging anything.
