#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The built-in web files, fetched by many clients at once: each arrives whole,
and in a ThreadSanitizer build no request thread writes the shared asset table.

  python3 tests/review_asset_test.py build-desktop/disk-space-analyzer

The race itself shows only in a ThreadSanitizer build:

  cmake -S . -B build-desktop/tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo \\
    -DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread
  cmake --build build-desktop/tsan -j2 --target disk-space-analyzer
  python3 tests/review_asset_test.py build-desktop/tsan/disk-space-analyzer
"""
import concurrent.futures
import glob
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
CLIENTS = 16
ROUNDS = 5
failed = 0


def check(name, ok, detail=None):
    global failed
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f" -- {detail}"))
    failed += not ok


def read(*path):
    with open(os.path.join(ROOT, *path), "rb") as f:
        return f.read()


def built_in_files():
    """URL -> bytes of every file CMakeLists.txt compiles in."""
    rows = re.findall(r'^  "(/[^|"]+)\|[^|"]+\|([^|"]+)"', read("CMakeLists.txt").decode(), re.M)
    files = {url: read(src) for url, src in rows}
    for path in glob.glob(os.path.join(ROOT, "web", "i18n", "*.json")):
        files["/i18n/" + os.path.basename(path)] = read(path)
    return files


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def main():
    binary = os.path.abspath(sys.argv[1])
    with open(binary, "rb") as f:
        tsan = b"__tsan_init" in f.read()
    files = built_in_files()
    check("CMakeLists.txt lists the built-in files", "/index.html" in files and "/app.js" in files, sorted(files))
    base = f"http://127.0.0.1:{free_port()}"

    def get(url):
        with urllib.request.urlopen(base + url, timeout=30) as r:
            return r.read()

    with tempfile.TemporaryDirectory(prefix="dsa-assets-") as tmp:
        log_path = os.path.join(tmp, "app.log")
        env = dict(os.environ, HOME=tmp, DSA_CONSOLE_ROOT=tmp, TSAN_OPTIONS="halt_on_error=0")
        with open(log_path, "wb") as log:
            proc = subprocess.Popen([binary, "--port", base.rsplit(":", 1)[1], tmp],
                                    env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            # Wait on the socket only: a request here would touch the table before the clients do.
            for _ in range(100):
                try:
                    socket.create_connection(("127.0.0.1", int(base.rsplit(":", 1)[1])), 1).close()
                    break
                except OSError:
                    time.sleep(0.1)
            start = threading.Barrier(CLIENTS)

            def client(n):
                bad = []
                urls = sorted(files)
                urls = urls[n % len(urls):] + urls[:n % len(urls)]
                start.wait(30)
                for _ in range(ROUNDS):
                    # The manifest reads the whole table (AssetAt), the files look one up (FindAsset).
                    if not get("/app.appcache").startswith(b"CACHE MANIFEST"):
                        bad.append("/app.appcache")
                    bad += [url for url in urls if get(url) != files[url]]
                return bad

            with concurrent.futures.ThreadPoolExecutor(CLIENTS) as pool:
                bad = [url for urls in pool.map(client, range(CLIENTS)) for url in urls]
            check(f"{CLIENTS} clients at once get every built-in file whole", not bad, sorted(set(bad)))
            check("the app still runs", proc.poll() is None, proc.returncode)
        finally:
            proc.terminate()
            try:
                proc.wait(10)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        with open(log_path, errors="replace") as f:
            reports = [r for r in f.read().split("==================") if "WARNING: ThreadSanitizer" in r]
    if tsan:
        races = [r for r in reports if re.search(r"FindAsset|AssetAt|g_assets", r)]
        check("no data race on the asset table", not races, races[0].strip() if races else None)
        others = {line for r in reports if r not in races for line in r.splitlines() if "SUMMARY:" in line}
        for line in sorted(others):
            print("note: another ThreadSanitizer report, not the asset table: " + line)
    else:
        print("skip no data race on the asset table (not a ThreadSanitizer build)")
    print("all asset tests passed" if not failed else f"{failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
