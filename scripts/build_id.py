#!/usr/bin/env python3
# The build id and the version of the payload the working tree builds.
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   python3 -I scripts/build_id.py                     the build id, such as 3f9c2a1
#   python3 -I scripts/build_id.py --version           the version, such as 1.6.2-local+3f9c2a1
#                                                      (1.6.2-dev+3f9c2a1 on CI)
#   python3 -I scripts/build_id.py --version --release the release version, such as 1.6.1
#   python3 -I scripts/build_id.py --header <file> [--release] [--override <version>]
#                                                      write both and the build time into
#                                                      a C header, only when they changed
#                                                      (CMake runs this)
#
# The build id is 7 hex digits made from what the payload is built from
# (BUILD_INPUTS): the files at HEAD, the changes not committed and the files git
# does not track yet. The same code gives the same id in every worktree, whoever
# builds it; a commit that touches no build input keeps it. "unknown" outside git.
#
# The version follows semver. CMakeLists.txt holds the last release
# (project(disk-space-analyzer VERSION X.Y.Z)), and only the Release workflow
# changes it. A release build (make RELEASE=1, passed by the Release workflow)
# is exactly that version. Every other build is a development build: the next
# patch, a prerelease tag, and the build id as build metadata. The tag is "dev"
# on CI (the CI environment variable is set, as GitHub Actions does) and "local"
# on a developer's machine, so 1.6.1 gives 1.6.2-dev+3f9c2a1 on CI and
# 1.6.2-local+3f9c2a1 locally. Both sort after the release they were built on,
# so the update check never offers that release back, and before whatever comes
# next (semver: 1.6.2-dev < 1.6.2-local < 1.6.2).
#
# The build time (BUILD_TIME, UTC ISO 8601) is set for development builds only;
# a release writes "". The same build id keeps the time it was first built at,
# so the header stays the same and nothing recompiles.
import argparse
import hashlib
import os
import re
import subprocess
import sys
import time

ID_LEN = 7  # git's short commit length: two different builds match 1 time in 268 million
BUILD_INPUTS = ["src", "web", "assets", "vendor", "patches", "cmake", "CMakeLists.txt", "Makefile"]
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], capture_output=True, check=True).stdout


def build_id():
    h = hashlib.sha256()
    try:
        h.update(git("ls-tree", "-r", "HEAD", "--", *BUILD_INPUTS))
        h.update(git("diff", "HEAD", "--binary", "--", *BUILD_INPUTS))
        untracked = git("ls-files", "--others", "--exclude-standard", "-z", "--", *BUILD_INPUTS)
    except (OSError, subprocess.CalledProcessError):
        return "unknown"
    for path in sorted(p for p in untracked.decode().split("\0") if p):
        h.update(path.encode() + b"\0")
        try:
            with open(os.path.join(ROOT, path), "rb") as f:
                h.update(f.read())
        except OSError:
            pass
    return h.hexdigest()[:ID_LEN]


def released_version():
    with open(os.path.join(ROOT, "CMakeLists.txt")) as f:
        m = re.search(r"^project\(disk-space-analyzer VERSION (\d+)\.(\d+)\.(\d+)[ )]", f.read(), re.M)
    if not m:
        sys.exit("CMakeLists.txt: no project(disk-space-analyzer VERSION X.Y.Z) line")
    return tuple(int(p) for p in m.groups())


def prerelease_tag():
    """"dev" for a build made on CI (CI set and not empty), "local" for one made locally."""
    return "dev" if os.environ.get("CI") else "local"


def version(release, ident):
    major, minor, patch = released_version()
    if release:
        return f"{major}.{minor}.{patch}"
    return f"{major}.{minor}.{patch + 1}-{prerelease_tag()}+{ident}"


def header_text(ident, ver, built):
    return f'#define APP_BUILD_ID "{ident}"\n#define APP_VERSION "{ver}"\n#define BUILD_TIME "{built}"\n'


def write_header(path, ident, ver, release):
    try:
        with open(path) as f:
            old = f.read()
    except OSError:
        old = ""
    built = ""
    if not release:
        # The same build id keeps its old time: the header stays the same.
        m = re.search(r'^#define APP_BUILD_ID "(.*)"$', old, re.M)
        t = re.search(r'^#define BUILD_TIME "(.+)"$', old, re.M)
        built = t.group(1) if m and t and m.group(1) == ident else \
            time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    text = header_text(ident, ver, built)
    if old == text:
        return  # unchanged: nothing recompiles
    os.makedirs(os.path.dirname(path), exist_ok=True)
    # A new header is dated a second later: CMake's Makefiles run on make 3.81 on
    # macOS, which compares whole seconds, and a header written in the second its
    # object was built in would leave the old id in the payload.
    time.sleep(1)
    with open(path + ".tmp", "w") as f:
        f.write(text)
    os.replace(path + ".tmp", path)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--version", action="store_true")
    p.add_argument("--release", action="store_true")
    p.add_argument("--header")
    p.add_argument("--override", default="", help="a version to report instead (to try updates)")
    a = p.parse_args()
    ident = build_id()
    ver = a.override or version(a.release, ident)
    if a.header:
        write_header(a.header, ident, ver, a.release)
    else:
        print(ver if a.version else ident)


if __name__ == "__main__":
    main()
