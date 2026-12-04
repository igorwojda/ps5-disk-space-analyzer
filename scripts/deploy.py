#!/usr/bin/env python3
# Put a build on the console, unless the console already runs it (make deploy).
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   [LEASE=<id>] [FORCE=1] python3 -I scripts/deploy.py <ps5-host> <elf> <build-id> <release-version>
#   [LEASE=<id>] [FORCE=1] python3 -I scripts/deploy.py --send <ps5-host> <elf>   (make send)
#
# Payload Manager and the ELF loader take any upload, and a payload cannot refuse
# to be replaced: agents keep off each other's builds only when every deploy path
# checks the lease. make deploy and make send both do, through this script, and
# while PhantomTester runs they send the ELF through its elf_run tool under the
# lease, never straight to the ELF loader: the server checks the lease itself.
#
# 1. Takes turns with other agents. Agents test on the console through
#    PhantomTester (http://<ps5-host>:9933/mcp), which holds the one console
#    lease. LEASE is the lease id its console_lock gave you: this renews it for
#    the restart (or takes the console when it is free, and prints the new lease
#    id). While PhantomTester runs, a deploy without LEASE is refused, also on a
#    free console: the agent that deploys holds the console. Without PhantomTester
#    running no agent is in the middle of a test, and it goes on.
#    --send then runs the ELF and shows its first output: through PhantomTester's
#    elf_run when it runs, else straight to the ELF loader (port 9021).
# 2. Skips the upload when /api/info already reports <build-id>.
# 3. Uploads through Payload Manager (port 8084), which also replaces the copy
#    autoload starts at boot, as disk-space-analyzer-v<release-version>.elf in
#    the slot local/disk-space-analyzer. When Payload Manager does not answer,
#    runs it through PhantomTester's elf_run (until the console restarts), or
#    straight through the ELF loader (port 9021) when PhantomTester is not running.
# 4. Waits until /api/info reports <build-id>: the old copy can still answer for
#    a moment.
#
# FORCE=1 skips steps 1 and 2: only when the user asks, or the agent holding the
# console is gone. APP_PORT (default 8833), PHANTOM_PORT (default 9933) and
# ELFLDR_PORT (default 9021) are the ports of the app, PhantomTester and the ELF loader.
import base64
import json
import os
import socket
import sys
import time
import urllib.parse
import urllib.request

PM_PORT = 8084
ELFLDR_PORT = int(os.environ.get("ELFLDR_PORT") or 9021)  # tests point it elsewhere
SLOT = "local/disk-space-analyzer"
RESTART_TTL_S = 600  # the lease while the payload restarts
WAIT_S = 30
SEND_OUTPUT_MS = 10000  # how long make send shows the payload's first output


def http(method, url, data=None, headers=None, timeout=5):
    req = urllib.request.Request(url, data=data, method=method, headers=headers or {})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def running_build(host, app_port):
    try:
        return json.loads(http("GET", f"http://{host}:{app_port}/api/info", timeout=3)).get("build")
    except (OSError, ValueError):
        return None


def phantom(host, port, tool, timeout=5, **args):
    """A PhantomTester tool's (structuredContent, isError, text), or None when it does not answer."""
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                       "params": {"name": tool, "arguments": args}}).encode()
    try:
        res = json.loads(http("POST", f"http://{host}:{port}/mcp", body,
                              {"Content-Type": "application/json",
                               "Accept": "application/json, text/event-stream"},
                              timeout=timeout))["result"]
    except (OSError, ValueError, KeyError, TypeError):
        return None
    text = " ".join(c.get("text", "") for c in res.get("content", []) if c.get("type") == "text")
    return res.get("structuredContent") or {}, bool(res.get("isError")), text


def take_turn(host, port, lease, restart=True):
    """Check the console is ours. Returns (lease, ttl_s to set back after), or exits. The lease
    is None when PhantomTester does not answer: no agent is testing."""
    info = phantom(host, port, "system_info")
    if info is None:
        print(f"PhantomTester does not answer on {host}:{port}: no agent is testing, no lease "
              "to check")
        return None, None
    held = (info[0].get("server") or {}).get("lock") or {}
    if not lease:
        who = f"locked by \"{held['holder']}\"" if held.get("holder") else "free"
        sys.exit(f"the console is {who}: take it with PhantomTester's console_lock and pass "
                 "LEASE=<your lease id>, so other agents know it is yours; FORCE=1 only when the "
                 "user asks, or the agent holding it is gone")
    mine = held.get("holder") == lease.split("#")[0]
    ttl = RESTART_TTL_S if restart else ((held.get("ttl_s") if mine else None) or 180)
    r = phantom(host, port, "console_lock", holder=lease, ttl_s=ttl)
    if r is None or not r[0].get("acquired"):
        sys.exit(r[2] if r else f"PhantomTester stopped answering on {host}:{port}")
    if r[0].get("lease") != lease:
        lease = r[0]["lease"]
        print(f"your lease was over: the console was free and is yours again with a new lease, "
              f"{lease}. Pass holder={lease} from now on.")
    return lease, ((held.get("ttl_s") if mine else None) or 180) if restart else None


def run_elf(host, phantom_port, lease, data, capture_ms=1000):
    """Start the ELF: through PhantomTester's elf_run under the lease, so it cannot replace a
    build another agent is testing, or straight to the ELF loader when PhantomTester is not
    running (lease None). Returns what the payload printed through elf_run, else ""."""
    if lease is None:
        with socket.create_connection((host, ELFLDR_PORT), timeout=10) as s:
            s.sendall(data)
        print(f"sent {len(data)} bytes to the ELF loader on {host}:{ELFLDR_PORT}")
        return ""
    r = phantom(host, phantom_port, "elf_run", timeout=60 + capture_ms / 1000, holder=lease,
                data_base64=base64.b64encode(data).decode(), capture_ms=capture_ms)
    if r is None or r[1]:
        sys.exit(f"PhantomTester's elf_run failed: {r[2] if r else 'no answer'}")
    print(f"sent {len(data)} bytes through PhantomTester's elf_run")
    return r[2]


def upload(host, elf, release_version, phantom_port, lease):
    with open(elf, "rb") as f:
        data = f.read()
    pm = {"X-PLDMGR-Request": "1"}
    name = urllib.parse.quote(f"disk-space-analyzer-v{release_version}.elf")
    try:
        http("GET", f"http://{host}:{PM_PORT}/processes_list", timeout=3)
    except OSError:
        print(f"Payload Manager does not answer on {host}:{PM_PORT}: running the ELF without "
              "installing it (until the console restarts)")
        run_elf(host, phantom_port, lease, data)
        return
    for mode in ("replace", "new"):  # "new" only when the slot does not exist yet
        try:
            http("POST", f"http://{host}:{PM_PORT}/manage:upload?filename={name}&mode={mode}", data,
                 dict(pm, **{"Content-Type": "application/octet-stream"}), timeout=60)
            break
        except OSError as e:
            if mode == "new":
                sys.exit(f"Payload Manager refused the upload: {e}")
    http("POST", f"http://{host}:{PM_PORT}/loadpayload:{SLOT}", b"", pm, timeout=30)
    print(f"uploaded {len(data)} bytes to Payload Manager ({SLOT}) and started it")


def main():
    phantom_port = int(os.environ.get("PHANTOM_PORT") or 9933)
    force = os.environ.get("FORCE") == "1"
    if sys.argv[1:2] == ["--send"] and len(sys.argv) == 4:
        host, elf = sys.argv[2:]
        lease = os.environ.get("LEASE") or None
        if not force:
            lease, _ = take_turn(host, phantom_port, lease, restart=False)
        with open(elf, "rb") as f:
            print(run_elf(host, phantom_port, lease, f.read(), SEND_OUTPUT_MS))
        return
    if len(sys.argv) != 5:
        sys.exit("usage: deploy.py <ps5-host> <elf> <build-id> <release-version>\n"
                 "       deploy.py --send <ps5-host> <elf>")
    host, elf, build, release_version = sys.argv[1:]
    app_port = int(os.environ.get("APP_PORT") or 8833)
    lease, restore_ttl = (os.environ.get("LEASE") or None), None
    if not force:
        lease, restore_ttl = take_turn(host, phantom_port, lease)
    try:
        if build != "unknown" and running_build(host, app_port) == build and not force:
            print(f"the console already runs build {build}: not sent (FORCE=1 sends it again)")
            return
        upload(host, elf, release_version, phantom_port, lease)
        end = time.time() + WAIT_S
        while running_build(host, app_port) != build:
            if time.time() > end:
                sys.exit(f"the app did not report build {build} on {host}:{app_port} within "
                         f"{WAIT_S} s")
            time.sleep(1)
        print(f"the console runs build {build}: http://{host}:{app_port}/")
    finally:
        if restore_ttl is not None:
            phantom(host, phantom_port, "console_lock", holder=lease, ttl_s=restore_ttl)


if __name__ == "__main__":
    main()
