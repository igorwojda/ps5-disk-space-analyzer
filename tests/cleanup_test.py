#!/usr/bin/env python3
"""Clean Up rules (src/cleanup.cpp), end to end.

Builds a fake console in a temporary folder, runs the desktop build on it
($DSA_CONSOLE_ROOT), scans it, and checks what /api/cleanup lists (safe,
check, or not at all) and what a delete keeps. Exits 1 when any case fails.

  make test
  python3 tests/cleanup_test.py build-desktop/disk-space-analyzer [--keep]

--keep leaves the fake console in place and prints where it is.
"""
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

MIB = 1024 * 1024
NOW = time.time()
OLD = NOW - 30 * 86400   # well past every age the rules wait for
HOURS_2 = NOW - 2 * 3600
DAYS_2 = NOW - 2 * 86400
DAYS_10 = NOW - 10 * 86400

SAFE, CHECK, ABSENT = 'safe', 'check', 'absent'


# ---------------------------------------------------------------- fake console

class Console:
    def __init__(self, root):
        self.root = root
        self.user = os.path.join(root, 'user')

    def path(self, rel):
        return os.path.join(self.root, rel)

    def file(self, rel, size=0, mtime=OLD, data=None):
        p = self.path(rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            if data is not None:
                f.write(data)
            # Real bytes: the scan counts blocks on disk, so a sparse file would be 0.
            left = size - (len(data) if data else 0)
            while left > 0:
                n = min(left, MIB)
                f.write(b'\0' * n)
                left -= n
        os.utime(p, (mtime, mtime))
        return p

    def folder(self, rel, mtime=None):
        p = self.path(rel)
        os.makedirs(p, exist_ok=True)
        if mtime is not None:
            os.utime(p, (mtime, mtime))
        return p

    def pkg(self, rel, content_id, ctype, flags=0, version=None, size=64 * 1024, mtime=OLD):
        """A package header the way src/cleanup.cpp reads it: "\\x7FCNT", the
        content ID at 0x40, type at 0x74, flags at 0x78 (big-endian), and an
        entry table with a param.sfo (entry 0x1000) holding APP_VER."""
        head = bytearray(0x1000)
        head[0:4] = b'\x7fCNT'
        head[0x40:0x40 + len(content_id)] = content_id.encode()
        struct.pack_into('>I', head, 0x74, ctype)
        struct.pack_into('>I', head, 0x78, flags)
        if version:
            sfo = make_sfo({'APP_VER': version})
            table, sfo_at = 0x200, 0x400
            struct.pack_into('>I', head, 0x10, 1)        # entry count
            struct.pack_into('>I', head, 0x18, table)    # entry table offset
            struct.pack_into('>I', head, table, 0x1000)  # param.sfo
            struct.pack_into('>I', head, table + 0x10, sfo_at)
            struct.pack_into('>I', head, table + 0x14, len(sfo))
            head[sfo_at:sfo_at + len(sfo)] = sfo
        return self.file(rel, size=max(size, len(head)), mtime=mtime, data=bytes(head))


def make_sfo(values):
    """A PARAM.SFO with text values: header, entries, keys, data."""
    keys, data, entries = b'', b'', []
    for k, v in values.items():
        raw = v.encode() + b'\0'
        entries.append((len(keys), len(raw), len(data)))
        keys += k.encode() + b'\0'
        data += raw
    key_at = 0x14 + 0x10 * len(entries)
    data_at = key_at + len(keys)
    out = bytearray(b'\0PSF') + struct.pack('<IIII', 0x101, key_at, data_at, len(entries))
    for ko, ln, do in entries:
        out += struct.pack('<HHIII', ko, 0x0204, ln, ln, do)
    return bytes(out + keys + data)


def cid(title, label):
    return 'EP0001-%s_00-%s' % (title, label)


# ---------------------------------------------------------------- cases

def build(c):
    """Fills the console; returns [(path relative to user/, expected, reason part)]."""
    cases = []

    def want(rel, expected, reason=''):
        cases.append((rel, expected, reason))

    # Installers of installed games, updates and add-ons.
    c.pkg('user/app/CUSA90003/app.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A)
    c.pkg('user/data/pkg/copy.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A)
    want('data/pkg/copy.pkg', SAFE, 'is installed. This is its installer.')

    # PS4Mount: the installed app.pkg is a link to the package the game runs from.
    c.pkg('user/data/pkg/linked.pkg', cid('CUSA90001', 'GAMEBBBBBBBBBBBB'), 0x1A)
    c.folder('user/app/CUSA90001')
    os.symlink(c.path('user/data/pkg/linked.pkg'), c.path('user/app/CUSA90001/app.pkg'))
    want('data/pkg/linked.pkg', ABSENT)

    # A game whose app.pkg was written just now: an install may still be running.
    c.pkg('user/app/CUSA90004/app.pkg', cid('CUSA90004', 'GAMECCCCCCCCCCCC'), 0x1A, mtime=NOW)
    c.pkg('user/data/pkg/installing.pkg', cid('CUSA90004', 'GAMECCCCCCCCCCCC'), 0x1A)
    want('data/pkg/installing.pkg', CHECK, 'was being installed in the last hour')

    # A game installed from somewhere else (no app.pkg of a matching size).
    c.pkg('user/app/CUSA90005/app.pkg', cid('CUSA90005', 'GAMEDDDDDDDDDDDD'), 0x1A, size=4 * MIB)
    c.pkg('user/data/pkg/other-size.pkg', cid('CUSA90005', 'GAMEDDDDDDDDDDDD'), 0x1A, size=64 * 1024)
    want('data/pkg/other-size.pkg', CHECK, 'runs from elsewhere')

    # A game that is not installed: its installer is not a leftover.
    c.pkg('user/data/pkg/not-installed.pkg', cid('CUSA90006', 'GAMEEEEEEEEEEEEE'), 0x1A)
    want('data/pkg/not-installed.pkg', ABSENT)

    # Add-ons: an installer copy, and a second name (hard link) of the installed ac.pkg.
    c.pkg('user/addcont/CUSA90003/DLCAAAAAAAAAAAAA/ac.pkg', cid('CUSA90003', 'DLCAAAAAAAAAAAAA'), 0x1B)
    c.pkg('user/data/pkg/dlc.pkg', cid('CUSA90003', 'DLCAAAAAAAAAAAAA'), 0x1B)
    want('data/pkg/dlc.pkg', SAFE, 'This add-on of')
    os.link(c.path('user/addcont/CUSA90003/DLCAAAAAAAAAAAAA/ac.pkg'), c.path('user/data/pkg/dlc-hardlink.pkg'))
    want('data/pkg/dlc-hardlink.pkg', ABSENT)

    # A license without data (PS4 0x1C, PS5 0x22) and a type the header does not
    # tell: never guessed from the name ("update").
    c.pkg('user/data/pkg/CUSA90003-update-unlock.pkg', cid('CUSA90003', 'UNLOCK0000000001'), 0x1C)
    want('data/pkg/CUSA90003-update-unlock.pkg', ABSENT)
    c.pkg('user/data/pkg/CUSA90003-update-ps5-unlock.pkg', cid('CUSA90003', 'UNLOCK0000000002'), 0x22)
    want('data/pkg/CUSA90003-update-ps5-unlock.pkg', ABSENT)
    c.pkg('user/data/pkg/CUSA90003-update-odd.pkg', cid('CUSA90003', 'ODDODDODDODDODD1'), 0x99)
    want('data/pkg/CUSA90003-update-odd.pkg', ABSENT)

    # Updates, by the installed patch.pkg's APP_VER.
    c.pkg('user/patch/CUSA90003/patch.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A, 0x40000000, '01.05')
    c.pkg('user/data/pkg/upd-same.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A, 0x40000000, '01.05')
    want('data/pkg/upd-same.pkg', SAFE, 'v01.05 of')
    c.pkg('user/data/pkg/upd-older.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A, 0x40000000, '01.03')
    want('data/pkg/upd-older.pkg', SAFE, 'A newer update of')
    c.pkg('user/data/pkg/upd-newer.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A, 0x40000000, '01.10')
    want('data/pkg/upd-newer.pkg', ABSENT)

    # On a USB drive: kept on purpose, maybe.
    c.pkg('mnt/usb0/copy.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A)

    # Directly in a folder game loaders scan.
    c.pkg('user/data/homebrew/CUSA90003-game.pkg', cid('CUSA90003', 'GAMEAAAAAAAAAAAA'), 0x1A)
    want('data/homebrew/CUSA90003-game.pkg', CHECK, 'A game loader may run it from this folder')

    # Homebrew: a game and its update are not two copies; two dumps are; the
    # copy a game runs from (mount.lnk) is never listed.
    c.folder('user/data/homebrew/CUSA90009')
    c.pkg('user/data/homebrew/CUSA90009-patch.pkg', cid('CUSA90009', 'GAMEFFFFFFFFFFFF'), 0x1A, 0x40000000, '01.01')
    want('data/homebrew/CUSA90009', ABSENT)
    want('data/homebrew/CUSA90009-patch.pkg', ABSENT)
    c.folder('user/data/homebrew/CUSA90010')
    c.folder('user/data/homebrew/CUSA90010-copy')
    want('data/homebrew/CUSA90010', CHECK, 'more than once')
    want('data/homebrew/CUSA90010-copy', CHECK, 'more than once')
    c.folder('user/data/homebrew/CUSA90011')
    c.folder('user/data/homebrew/CUSA90011-copy')
    c.file('user/app/CUSA90011/mount.lnk', data=c.path('user/data/homebrew/CUSA90011').encode() + b'\n')
    want('data/homebrew/CUSA90011', ABSENT)
    want('data/homebrew/CUSA90011-copy', CHECK, 'runs from another copy')
    # A dump folder and a disk image of the same game are two copies.
    c.folder('user/data/homebrew/CUSA90013')
    c.file('user/data/homebrew/CUSA90013.exfat', 1024)
    want('data/homebrew/CUSA90013', CHECK, 'more than once')
    want('data/homebrew/CUSA90013.exfat', CHECK, 'more than once')
    # The parts of one split package are not: without one the rest is useless.
    c.pkg('user/data/homebrew/CUSA90014-game.pkg.part0', cid('CUSA90014', 'GAMEGGGGGGGGGGGG'), 0x1A)
    c.file('user/data/homebrew/CUSA90014-game.pkg.part1', 64 * 1024)
    want('data/homebrew/CUSA90014-game.pkg.part0', ABSENT)
    want('data/homebrew/CUSA90014-game.pkg.part1', ABSENT)
    c.pkg('user/data/homebrew/CUSA90015-game_0.pkg', cid('CUSA90015', 'GAMEHHHHHHHHHHHH'), 0x1A)
    c.file('user/data/homebrew/CUSA90015-game_1.pkg', 64 * 1024)
    want('data/homebrew/CUSA90015-game_0.pkg', ABSENT)
    want('data/homebrew/CUSA90015-game_1.pkg', ABSENT)
    # Nor is a file kept beside a game, also when the game runs from its folder.
    c.folder('user/data/homebrew/CUSA90016')
    c.file('user/data/homebrew/CUSA90016.txt', data=b'notes')
    want('data/homebrew/CUSA90016', ABSENT)
    want('data/homebrew/CUSA90016.txt', ABSENT)
    c.file('user/data/homebrew/CUSA90011.txt', data=b'notes')
    want('data/homebrew/CUSA90011.txt', ABSENT)
    # A game's own files are never listed by their names, in the folder it
    # runs from or in any dump (sce_sys, eboot.bin).
    c.file('user/data/homebrew/CUSA90011/data/effects.part', 2 * MIB)
    want('data/homebrew/CUSA90011/data/effects.part', ABSENT)
    c.file('user/data/homebrew/CUSA90011/logs/engine.log', 11 * MIB)
    want('data/homebrew/CUSA90011/logs/engine.log', ABSENT)
    c.folder('user/data/games/MyGame')
    c.file('user/app/CUSA90012/mount.lnk', data=c.path('user/data/games/MyGame').encode() + b'\n')
    c.file('user/data/games/MyGame/effects.part', 2 * MIB)
    want('data/games/MyGame/effects.part', ABSENT)
    c.file('user/data/dumps/Other/sce_sys/param.json', data=b'{}')
    c.file('user/data/dumps/Other/effects.part', 2 * MIB)
    want('data/dumps/Other/effects.part', ABSENT)
    c.file('user/data/dumps/Third/eboot.bin', 1024)
    c.file('user/data/dumps/Third/debug.log', 11 * MIB)
    want('data/dumps/Third/debug.log', ABSENT)
    # Outside a game folder the same names still are.
    c.file('user/data/dumps/stray.part', 2 * MIB)
    want('data/dumps/stray.part', SAFE, 'Unfinished transfer')

    # Logs.
    c.file('user/data/logs/app.log', 11 * MIB)
    want('data/logs/app.log', SAFE, 'Log file')
    c.file('user/data/logs/small.log', 1 * MIB)
    want('data/logs/small.log', ABSENT)
    c.file('user/data/logs/db/000005.log', 11 * MIB)
    want('data/logs/db/000005.log', ABSENT)
    c.file('user/data/logs/live.log', 11 * MIB, mtime=NOW)
    want('data/logs/live.log', CHECK, 'written in the last hour')

    # Unfinished transfers and temporary files.
    c.file('user/data/dl/a.part', 2 * MIB)
    want('data/dl/a.part', SAFE, 'Unfinished transfer')
    c.file('user/data/dl/b.pkg.part', 2 * MIB)
    want('data/dl/b.pkg.part', SAFE, 'Unfinished transfer')
    c.file('user/data/dl/fresh.part', 2 * MIB, mtime=NOW)
    want('data/dl/fresh.part', ABSENT)
    c.file('user/data/dl/tiny.part', 64 * 1024)
    want('data/dl/tiny.part', ABSENT)
    c.file('user/data/dl/split.pkg.part0', 2 * MIB)
    want('data/dl/split.pkg.part0', ABSENT)
    c.file('user/data/dl/c.partial', 2 * MIB)
    want('data/dl/c.partial', CHECK, 'Unfinished download')
    c.file('user/data/dl/d.partial', 2 * MIB)
    c.file('user/data/dl/d.partial.json', data=b'{}')
    want('data/dl/d.partial', ABSENT)
    c.file('user/data/dl/e.tmp', 2 * MIB)
    want('data/dl/e.tmp', CHECK, 'Temporary file')
    c.file('user/data/dl/up.ava-part', 2 * MIB, mtime=DAYS_10)
    want('data/dl/up.ava-part', SAFE, 'Unfinished ps5upload upload')
    c.file('user/data/dl/resumable.ava-part', 2 * MIB, mtime=DAYS_2)
    want('data/dl/resumable.ava-part', ABSENT)

    # ps5upload's temporary files: an install reads pkg_temp for up to an hour.
    c.file('user/data/ps5upload/pkg_temp/done.pkg', 2 * MIB, mtime=HOURS_2)
    want('data/ps5upload/pkg_temp/done.pkg', SAFE, 'ps5upload temporary file, untouched for 2 hours')
    c.file('user/data/ps5upload/pkg_temp/installing.pkg', 2 * MIB, mtime=NOW - 20 * 60)
    want('data/ps5upload/pkg_temp/installing.pkg', ABSENT)

    # PS5-CoreDump-Dumper: only its coredumps.
    c.file('user/data/ps5-coredump-dumper/coredumps/CUSA90003_1/core.bin', 2 * MIB)
    c.file('user/data/ps5-coredump-dumper/runs/r.bin', 2 * MIB)
    c.file('user/data/ps5-coredump-dumper/dumper.lock', data=b'1')
    want('data/ps5-coredump-dumper/coredumps', SAFE, 'Crash dumps')
    want('data/ps5-coredump-dumper', ABSENT)
    want('data/ps5-coredump-dumper/runs', ABSENT)
    c.file('user/data/crash/game.prosperodmp', 2 * MIB)
    want('data/crash/game.prosperodmp', SAFE, 'Crash dump')

    # What a game that is not installed left behind.
    c.file('user/patch/CUSA90078/x.bin', 2 * MIB)
    want('patch/CUSA90078', CHECK, 'Update of a game that is not installed')
    c.file('user/patch/CUSA90077/x.bin', 2 * MIB)
    c.folder('mnt/ext0/ps5/user/app/CUSA90077')   # installed where some loaders keep it
    want('patch/CUSA90077', ABSENT)
    c.file('user/patch/CUSA90003/x.bin', 2 * MIB)  # the game is installed
    want('patch/CUSA90003', ABSENT)
    c.file('user/addcont/CUSA90079/DLCBBBBBBBBBBBBB/ac.pkg', 2 * MIB)
    want('addcont/CUSA90079', CHECK, 'Add-ons of a game that is not installed')
    c.file('user/appmeta/CUSA90080/icon0.png', 2 * MIB)
    want('appmeta/CUSA90080', CHECK, 'Home screen info of a game that is not installed')
    c.file('user/download/CUSA90081/download0.dat', 2 * MIB)
    want('download/CUSA90081', CHECK, 'Download data of a game that is not installed')
    c.file('user/download/PPSA01650/download0.dat', 2 * MIB)  # YouTube: Y2JB lives in it
    want('download/PPSA01650', ABSENT)

    # Playden: staging of an install it is preparing stays.
    c.file('user/data/playden/runtime-state/installs.json', data=json.dumps({
        'schema_version': 1, 'reservations': [], 'installs': [
            {'install_id': 'steam-1', 'title_id': 'FAKE78001', 'install_path': '/data/playden-games/1', 'state': 'preparing'},
            {'install_id': 'steam-2', 'title_id': 'FAKE78002', 'install_path': '/data/playden-games/2', 'state': 'failed'},
        ]}).encode())
    c.folder('user/data/playden/games')
    for name in ('title-steam-1', 'title-steam-2'):
        c.file('user/data/playden/staging/%s/f' % name, 2 * MIB)
        c.folder('user/data/playden/staging/' + name, mtime=OLD)
    want('data/playden/staging/title-steam-1', ABSENT)
    want('data/playden/staging/title-steam-2', CHECK, 'earlier Playden install')

    # System software update file.
    c.file('user/data/PS5UPDATE.PUP', 2 * MIB)
    want('data/PS5UPDATE.PUP', CHECK, 'System software update file')

    # Saves: never, whatever is in them.
    c.file('user/home/10000000/savedata_prospero/CUSA90003/x.part', 2 * MIB)
    want('home/10000000/savedata_prospero/CUSA90003/x.part', ABSENT)

    # For the delete checks below.
    c.file('user/data/del/changed.part', 2 * MIB)
    c.file('user/data/del/same.part', 2 * MIB)
    return cases


# ---------------------------------------------------------------- the app

class App:
    def __init__(self, binary, console):
        self.console = console
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        env = dict(os.environ, DSA_CONSOLE_ROOT=console.root, HOME=os.path.join(console.root, 'home'))
        os.makedirs(env['HOME'], exist_ok=True)
        self.log = open(os.path.join(console.root, 'app.log'), 'wb')
        self.proc = subprocess.Popen([binary, '--port', str(self.port), console.user],
                                     env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.wait(lambda: self.get('/api/storages') is not None, 'the app to start')

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()

    def get(self, path):
        try:
            with urllib.request.urlopen('http://127.0.0.1:%d%s' % (self.port, path), timeout=5) as r:
                return json.load(r)
        except OSError:
            return None

    def post(self, path):
        req = urllib.request.Request('http://127.0.0.1:%d%s' % (self.port, path), data=b'',
                                     method='POST', headers={'x-dsa': '1'})
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.load(r)

    def wait(self, ok, what, seconds=60):
        end = time.time() + seconds
        while time.time() < end:
            if self.proc.poll() is not None:
                sys.exit('The app stopped while waiting for %s (see %s/app.log)' % (what, self.console.root))
            if ok():
                return
            time.sleep(0.2)
        sys.exit('Timed out waiting for %s' % what)

    def scan(self):
        q = urllib.parse.quote(self.console.user)
        self.post('/api/scan?path=' + q)
        out = {}

        def ready():
            r = self.get('/api/cleanup')
            if r and r.get('state') == 'ready' and not r.get('namesPending'):
                out['items'] = r['items']
                return True
            return False
        self.wait(ready, 'the scan')
        return out['items']

    def delete(self, ids):
        before = (self.get('/api/status') or {}).get('result', {}).get('seq', 0)
        scan = self.get('/api/status')['scan']
        self.post('/api/delete?ids=%s&scan=%s' % (','.join(str(i) for i in ids), scan))
        out = {}

        def done():
            s = self.get('/api/status')
            if s and s.get('phase') == 'ready' and s.get('result', {}).get('seq', 0) > before:
                out['result'] = s['result']
                return True
            return False
        self.wait(done, 'the delete')
        return out['result']


# ---------------------------------------------------------------- checks

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 1:
        sys.exit(__doc__)
    binary = os.path.abspath(args[0])
    keep = '--keep' in sys.argv
    root = tempfile.mkdtemp(prefix='dsa-cleanup-')
    console = Console(os.path.realpath(root))
    failures = []
    app = None
    try:
        cases = build(console)
        app = App(binary, console)
        items = app.scan()
        prefix = console.user + '/'
        listed = {x['path'][len(prefix):]: x for x in items if x['path'].startswith(prefix)}

        for rel, expected, reason in cases:
            x = listed.get(rel)
            got = ABSENT if x is None else SAFE if x['safe'] else CHECK
            ok = got == expected and (x is None or reason in x.get('reason', ''))
            print('%s %-6s %-55s %s' % ('ok  ' if ok else 'FAIL', expected, rel, x.get('reason', '') if x else ''))
            if not ok:
                failures.append('%s: expected %s%s, got %s%s' % (
                    rel, expected, ' (%s)' % reason if reason else '', got,
                    ' (%s)' % x['reason'] if x else ''))

        # A delete keeps what changed since the scan.
        ids = {x['path'][len(prefix):]: x['id'] for x in items if x['path'].startswith(prefix)}
        changed, same = 'data/del/changed.part', 'data/del/same.part'
        dumps = 'data/ps5-coredump-dumper/coredumps'
        # File times count whole seconds, so a write in the scan's second would look
        # unchanged: date the writes later instead of waiting for the clock.
        later = int(time.time()) + 2
        for rel in (changed, 'data/ps5-coredump-dumper/coredumps/CUSA90003_1/core.bin'):
            with open(console.path('user/' + rel), 'ab') as f:
                f.write(b'more')
            os.utime(console.path('user/' + rel), (later, later))
        result = app.delete([ids[changed], ids[same], ids[dumps]])
        notes = ' | '.join(result.get('notes', []))
        checks = [
            ('a file changed since the scan is kept', os.path.exists(console.path('user/' + changed))),
            ('a file unchanged since the scan is deleted', not os.path.exists(console.path('user/' + same))),
            ('a folder with a file changed since the scan is kept', os.path.exists(console.path('user/' + dumps))),
            ('the delete says why it kept them',
             'changed.part changed since the scan' in notes and 'coredumps changed since the scan' in notes),
        ]
        for what, ok in checks:
            print('%s delete: %s' % ('ok  ' if ok else 'FAIL', what))
            if not ok:
                failures.append('delete: %s (notes: %s)' % (what, notes))

        # Ids from an earlier scan, sent with the new scan's name (a mark
        # pressed while the page loads the new list), delete nothing: ids are
        # never reused, so they cannot name a different item now.
        old = [x['id'] for x in items]
        before = app.get('/api/status')['scan']
        app.scan()
        scan = app.get('/api/status')['scan']
        on_disk = sorted(os.path.join(d, n) for d, _, ns in os.walk(console.user) for n in ns)
        try:
            app.post('/api/delete?ids=%s&scan=%s' % (','.join(str(i) for i in old), scan))
            refused = False
        except urllib.error.HTTPError as e:
            refused = e.code == 400
        kept = sorted(os.path.join(d, n) for d, _, ns in os.walk(console.user) for n in ns) == on_disk
        ok = scan != before and refused and kept
        print('%s rescan: ids from the last scan delete nothing' % ('ok  ' if ok else 'FAIL'))
        if not ok:
            failures.append('rescan: old ids (scan %s -> %s) refused=%s, files kept=%s' % (before, scan, refused, kept))
    finally:
        if app:
            app.stop()
        if keep:
            print('Fake console kept in', console.root)
        else:
            shutil.rmtree(root, ignore_errors=True)

    if failures:
        print('\n%d failed:' % len(failures))
        for f in failures:
            print('  ' + f)
        sys.exit(1)
    print('\nAll Clean Up checks passed.')


if __name__ == '__main__':
    main()
