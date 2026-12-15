#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# The version and build id (scripts/build_id.py), what the desktop build reports in
# /api/info, and when scripts/deploy.py sends nothing.
#
#   python3 tests/version_test.py build-desktop/disk-space-analyzer
import base64
import http.server
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failed = 0


def check(name, ok, detail=None):
    global failed
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f" -- {detail}"))
    failed += not ok


def script(name, *args, env=None):
    return subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", name), *args],
                          capture_output=True, text=True, timeout=60,
                          env=dict(os.environ, **(env or {})))


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class FakePhantom(http.server.BaseHTTPRequestHandler):
    """PhantomTester's lease: "agent-a" holds the console (holder None: it is free)."""
    holder = "agent-a"
    elf_runs = []  # the size of each ELF elf_run got

    def do_POST(self):
        req = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        name, args = req["params"]["name"], req["params"]["arguments"]
        if name == "elf_run" and args.get("holder") == "agent-a#1":
            data = base64.b64decode(args["data_base64"])
            self.elf_runs.append(len(data))
            sc, err, text = {"bytes_sent": len(data)}, False, "payload says hi"
        elif name == "elf_run":
            sc, err, text = {}, True, "Your lease is over"
        elif name == "system_info":
            lock = {"holder": self.holder, "ttl_s": 180} if self.holder else {"holder": None}
            sc, err, text = {"server": {"lock": lock}}, False, ""
        elif self.holder is None or args.get("holder", "").split("#")[0] == self.holder:
            sc, err, text = {"acquired": True, "lease": "agent-a#1"}, False, "acquired"
        else:
            sc, err, text = {"acquired": False}, True, 'The console is in use by "agent-a"'
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "result": {
            "structuredContent": sc, "isError": err, "content": [{"type": "text", "text": text}]}})
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(body.encode())

    def log_message(self, *args):
        pass


def main():
    binary = sys.argv[1]
    with open(os.path.join(ROOT, "CMakeLists.txt")) as f:
        major, minor, patch = map(int, re.search(
            r"^project\(disk-space-analyzer VERSION (\d+)\.(\d+)\.(\d+)", f.read(), re.M).groups())
    ident = script("build_id.py").stdout.strip()
    dev = script("build_id.py", "--version").stdout.strip()
    release = script("build_id.py", "--version", "--release").stdout.strip()
    check("the build id is 7 hex digits", re.fullmatch(r"[0-9a-f]{7}", ident), ident)
    check("the build id does not change between runs", script("build_id.py").stdout.strip() == ident)
    tag = "dev" if os.environ.get("CI") else "local"
    check(f"a development build here is the next patch, -{tag} and the build id",
          dev == f"{major}.{minor}.{patch + 1}-{tag}+{ident}", dev)
    on_ci = script("build_id.py", "--version", env={"CI": "true"}).stdout.strip()
    check("a build on CI (CI set) is the next patch, -dev and the build id",
          on_ci == f"{major}.{minor}.{patch + 1}-dev+{ident}", on_ci)
    for unset in ({"CI": ""}, None):
        env = dict(os.environ, CI="") if unset else {k: v for k, v in os.environ.items() if k != "CI"}
        p = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "build_id.py"), "--version"],
                           capture_output=True, text=True, timeout=60, env=env)
        local = p.stdout.strip()
        check(f"a local build (CI {'empty' if unset else 'unset'}) is the next patch, -local and the build id",
              local == f"{major}.{minor}.{patch + 1}-local+{ident}", local)
    check("a release ignores CI",
          script("build_id.py", "--version", "--release", env={"CI": "true"}).stdout.strip()
          == script("build_id.py", "--version", "--release", env={"CI": ""}).stdout.strip())
    check("a release is the version in CMakeLists.txt", release == f"{major}.{minor}.{patch}", release)

    # The build time: set for development builds, kept while the build id stays.
    hdr = os.path.join(tempfile.mkdtemp(prefix="build-info-"), "build_info_values.h")
    def built():
        with open(hdr) as f:
            return re.search(r'^#define BUILD_TIME "(.*)"$', f.read(), re.M).group(1)
    script("build_id.py", "--header", hdr)
    first = built()
    check("a development header has the build time in UTC",
          re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", first), first)
    with open(hdr) as f:
        old_text = f.read().replace(first, "2000-01-01T00:00:00Z")
    with open(hdr, "w") as f:
        f.write(old_text)
    script("build_id.py", "--header", hdr)
    with open(hdr) as f:
        check("the same build id keeps its build time and the header", f.read() == old_text)
    with open(hdr, "w") as f:
        f.write(old_text.replace(ident, "0000000"))
    script("build_id.py", "--header", hdr)
    check("another build id gets a new build time", built() >= first, (first, built()))
    script("build_id.py", "--header", hdr, "--release")
    check("a release header has no build time", built() == "", built())

    port = free_port()
    data = tempfile.mkdtemp(prefix="version-test-")
    proc = subprocess.Popen([binary, "--port", str(port), data], stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        info = None
        for _ in range(100):
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/info", timeout=1) as r:
                    info = json.loads(r.read())
                break
            except OSError:
                time.sleep(0.1)
        check("/api/info reports the version and the build id",
              info is not None and info.get("version") == dev and info.get("build") == ident, info)
        check("/api/info of a development build reports when it was built",
              info is not None and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", info.get("built", "")),
              info)

        # make deploy: no PhantomTester here, so no lease to check.
        no_phantom = {"APP_PORT": str(port), "PHANTOM_PORT": str(free_port()), "LEASE": "", "FORCE": ""}
        p = script("deploy.py", "127.0.0.1", binary, ident, release, env=no_phantom)
        check("deploy sends nothing when the console already runs the build",
              p.returncode == 0 and "already runs" in p.stdout, (p.returncode, p.stdout, p.stderr))

        fake = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FakePhantom)
        threading.Thread(target=fake.serve_forever, daemon=True).start()
        held = dict(no_phantom, PHANTOM_PORT=str(fake.server_address[1]))
        p = script("deploy.py", "127.0.0.1", binary, "0000000", release, env=held)
        check("deploy without a lease refuses while an agent holds the console",
              p.returncode != 0 and 'locked by "agent-a"' in p.stderr, (p.returncode, p.stderr))
        p = script("deploy.py", "127.0.0.1", binary, "0000000", release, env=dict(held, LEASE="agent-b#1"))
        check("deploy with another agent's lease refuses",
              p.returncode != 0 and 'in use by "agent-a"' in p.stderr, (p.returncode, p.stderr))
        p = script("deploy.py", "127.0.0.1", binary, ident, release, env=dict(held, LEASE="agent-a#1"))
        check("deploy with the holder's lease goes on (and sends nothing: same build)",
              p.returncode == 0 and "already runs" in p.stdout, (p.returncode, p.stdout, p.stderr))
        p = script("deploy.py", "--send", "127.0.0.1", binary, env=held)
        check("make send without a lease refuses while an agent holds the console",
              p.returncode != 0 and 'locked by "agent-a"' in p.stderr and not FakePhantom.elf_runs,
              (p.returncode, p.stderr))
        p = script("deploy.py", "--send", "127.0.0.1", binary, env=dict(held, LEASE="agent-a#1"))
        check("make send with the holder's lease sends the ELF through elf_run",
              p.returncode == 0 and FakePhantom.elf_runs == [os.path.getsize(binary)]
              and "payload says hi" in p.stdout, (p.returncode, p.stdout, p.stderr))
        FakePhantom.holder = None
        p = script("deploy.py", "127.0.0.1", binary, ident, release, env=held)
        check("deploy without a lease refuses on a free console too, while PhantomTester runs",
              p.returncode != 0 and "console is free" in p.stderr, (p.returncode, p.stderr))
        p = script("deploy.py", "--send", "127.0.0.1", binary, env=held)
        check("... and so does make send", p.returncode != 0 and "console is free" in p.stderr,
              (p.returncode, p.stderr))
        # No PhantomTester: nobody is testing, so make send goes straight to the ELF loader.
        loader = socket.create_server(("127.0.0.1", 0))
        got = []
        def take():
            c, _ = loader.accept()
            with c:
                n = 0
                while chunk := c.recv(1 << 16):
                    n += len(chunk)
                got.append(n)
        t = threading.Thread(target=take)
        t.start()
        p = script("deploy.py", "--send", "127.0.0.1", binary,
                   env=dict(no_phantom, ELFLDR_PORT=str(loader.getsockname()[1])))
        t.join(10)
        loader.close()
        check("make send without PhantomTester sends straight to the ELF loader",
              p.returncode == 0 and got == [os.path.getsize(binary)], (p.returncode, got, p.stderr))
        p = script("deploy.py", "--send", "127.0.0.1", binary,
                   env=dict(held, FORCE="1", LEASE="agent-a#1"))
        check("FORCE=1 skips the lease check", p.returncode == 0 and "locked" not in p.stderr,
              (p.returncode, p.stderr))
        fake.shutdown()
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print("all version tests passed" if not failed else f"{failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
