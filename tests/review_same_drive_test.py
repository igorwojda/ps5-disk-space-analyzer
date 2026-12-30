#!/usr/bin/env python3
"""Moves within a drive, end to end: what the server does once a rename is done.

A renamed item keeps its place in the scan (no walk of the folder it went to),
and a move counts as cancelled only when that left something where it was.
Runs the desktop build on a temporary folder, on a free port. Exits 1 when any
case fails.

  python3 tests/review_same_drive_test.py build-desktop/disk-space-analyzer [--other-drive DIR]

--other-drive: a folder on another volume (a mounted disk image, for example):
also checks a move from there. Its files go in a temporary folder inside.
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

OLD = time.time() - 30 * 86400
BULK = 20000  # entries a walk of the scan root would go through
MANY = 1500   # items in the move that is cancelled early


def write(path, size=4096):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(b'x' * size)
    os.utime(path, (OLD, OLD))


class App:
    def __init__(self, binary, tmp, folders):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        env = dict(os.environ, DSA_CONSOLE_ROOT=tmp, HOME=os.path.join(tmp, 'home'))
        os.makedirs(env['HOME'])
        self.log_path = os.path.join(tmp, 'app.log')
        self.log = open(self.log_path, 'wb')
        self.proc = subprocess.Popen([binary, '--port', str(self.port)] + folders, env=env,
                                     stdout=self.log, stderr=subprocess.STDOUT)
        self.wait(lambda: self.up(), 'the app to start')

    def up(self):
        try:
            return self.call('/api/storages') is not None
        except OSError:
            return False

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()

    def call(self, path, body=None):
        data = None if body is None else urllib.parse.urlencode(body).encode()
        req = urllib.request.Request('http://127.0.0.1:%d%s' % (self.port, path), data=data, headers={'x-dsa': '1'})
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.load(r)

    def wait(self, ok, what, seconds=30):
        end = time.time() + seconds
        while time.time() < end:
            if self.proc.poll() is not None:
                sys.exit('The app stopped while waiting for %s' % what)
            got = ok()
            if got:
                return got
            time.sleep(0.02)
        sys.exit('Timed out waiting for %s' % what)

    def scan(self, folder):
        before = self.call('/api/status').get('scan')
        self.call('/api/scan?path=' + urllib.parse.quote(folder), {})

        def ready():
            s = self.call('/api/status')
            return s if s['phase'] == 'ready' and s.get('scan') not in (None, before) else None
        self.wait(ready, 'the scan')

    def node(self, id=None):
        return self.call('/api/node' + ('' if id is None else '?id=%d' % id))

    def find(self, *names):
        n = self.node()
        for name in names:
            n = self.node(next(c['id'] for c in n['children'] if c['name'] == name))
        return n

    def move(self, dest, ids=(), srcs=(), cancel=False):
        """Moves, returns (result, folders walked for it): a single file scanned again is no walk."""
        s = self.call('/api/status')
        with open(self.log_path) as f:
            f.seek(0, os.SEEK_END)
            log_at = f.tell()
        self.call('/api/move', {'dest': dest, 'scan': s['scan'], 'ids': ','.join(map(str, ids)),
                                'srcs': '\n'.join(srcs), 'sizes': ','.join('4096' for _ in srcs)})
        if cancel:
            self.call('/api/move/cancel', {})

        def done():
            now = self.call('/api/status')
            return now['result'] if now['phase'] == 'ready' and now['result']['seq'] > s['result']['seq'] else None
        result = self.wait(done, 'the move')
        with open(self.log_path) as f:
            f.seek(log_at)
            walks = [ln.split('walk ', 1)[1].split(':', 1)[0] for ln in f if '] walk ' in ln]
        return result, [w for w in walks if not os.path.isfile(w)]


def tree(app, id=None, skip=('bulk', 'many')):
    """The scan as {path: (size, files)}, without the big folders' contents."""
    n = app.node(id)
    out = {n['path']: (n['size'], n['files'])}
    for c in n['children']:
        if c['dir'] and c['name'] not in skip:
            out.update(tree(app, c['id'], skip))
        else:
            out[n['path'] + '/' + c['name']] = (c['size'], c['files'])
    return out


def main():
    args = sys.argv[1:]
    other = None
    if '--other-drive' in args:
        at = args.index('--other-drive')
        other = args[at + 1]
        del args[at:at + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    failures = []

    def check(what, ok, detail=''):
        print('%s %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            failures.append('%s (%s)' % (what, detail))

    tmp = os.path.realpath(tempfile.mkdtemp(prefix='dsa-same-drive-'))
    away = None
    app = None
    try:
        root, second = os.path.join(tmp, 'scan'), os.path.join(tmp, 'second')
        os.makedirs(os.path.join(root, 'bulk'))
        for i in range(BULK):
            open(os.path.join(root, 'bulk', 'f%d' % i), 'w').close()
        os.utime(os.path.join(root, 'bulk'), (OLD, OLD))
        for i in range(MANY):
            write(os.path.join(root, 'many', 'm%d' % i), 1)
        for name in ('one.bin', 'taken.bin', 'late0', 'late1', 'late2', 'late3', 'late4', 'swap'):
            write(os.path.join(root, 'from', name))
        write(os.path.join(root, 'from', 'folder', 'deep', 'inner.bin'), 50000)
        write(os.path.join(root, 'to', 'taken.bin'), 8192)
        write(os.path.join(root, 'to', 'swap', 'old.bin'), 20000)
        write(os.path.join(second, 'cut', 'cut.bin'), 12288)
        write(os.path.join(second, 'cut.txt'))
        write(os.path.join(second, 'protected', 'deep', 'savedata', 'slot.bin'))
        for d, _, _ in os.walk(tmp):
            os.utime(d, (OLD, OLD))
        folders = [root, second]
        if other:
            away = tempfile.mkdtemp(prefix='dsa-same-drive-', dir=other)
            write(os.path.join(away, 'copied', 'copied.bin'), 30000)
            os.utime(os.path.join(away, 'copied'), (OLD, OLD))
            folders.append(away)
        app = App(os.path.abspath(args[0]), tmp, folders)
        app.scan(root)

        # A paste from a different storage can arrive during the game count.
        try:
            app.call('/api/move', {'dest': root, 'srcs': second + '/protected'})
            check('a cut folder holding saves is refused', False)
        except urllib.error.HTTPError as error:
            body = json.load(error)
            check('a cut folder holding saves is refused',
                  error.code == 400 and 'Game saves are protected' in body['error'], body)
        app.wait(lambda: app.call('/api/games')['state'] == 'ready', 'the count after a refused paste')
        check('the protected folder stays in place',
              os.path.isfile(second + '/protected/deep/savedata/slot.bin') and not os.path.exists(root + '/protected'))

        def same_as_rescan(what):
            shown = tree(app)
            app.scan(root)
            fresh = tree(app)
            diff = {p: (shown.get(p), fresh.get(p)) for p in set(shown) | set(fresh) if shown.get(p) != fresh.get(p)}
            check('%s: the tree equals a new scan' % what, not diff, diff)

        # A file to the scan root.
        id = app.find('from', 'one.bin')['id']
        r, walks = app.move(root, [id])
        check('file to the root: moved', r['removed'] == 1 and not r['errors'] and os.path.exists(root + '/one.bin'), r)
        check('file to the root: nothing walked', not walks, walks)
        check('file to the root: keeps its id', app.find('one.bin')['id'] == id)
        same_as_rescan('file to the root')

        # A folder, with what is in it.
        inner = app.find('from', 'folder', 'deep', 'inner.bin')['id']
        r, walks = app.move(root + '/to', [app.find('from', 'folder')['id']])
        check('folder: moved, nothing walked', r['removed'] == 1 and not walks, (r, walks))
        check('folder: files inside have their new path',
              app.find('to', 'folder', 'deep', 'inner.bin')['id'] == inner and
              app.node(inner)['path'] == root + '/to/folder/deep/inner.bin')
        same_as_rescan('folder')

        # The name is taken: left alone, still one file in the tree, and scanned
        # again, as it may have changed since.
        write(root + '/from/taken.bin', 40960)
        r, walks = app.move(root + '/to', [app.find('from', 'taken.bin')['id']])
        check('name taken: not moved, nothing walked', r['removed'] == 0 and r['errors'] == 1 and not walks, (r, walks))
        same_as_rescan('name taken')

        # The scan still lists an entry of that name, which is gone from the drive.
        shutil.rmtree(root + '/to/swap')
        r, _ = app.move(root + '/to', [app.find('from', 'swap')['id']])
        check('stale entry: replaced', r['removed'] == 1, r)
        same_as_rescan('stale entry')

        # Items cut in an earlier scan of another folder: only they are scanned.
        r, walks = app.move(root, srcs=[second + '/cut', second + '/cut.txt'])
        check('cut items: only they are walked', r['removed'] == 2 and walks == [root + '/cut'], (r, walks))
        same_as_rescan('cut items')

        # Cancelled once the only item may have moved already: one or the other.
        for i in range(5):
            r, _ = app.move(root, [app.find('from', 'late%d' % i)['id']], cancel=True)
            check('late cancel %d: cancelled only when not moved' % i, r['cancelled'] == (r['removed'] < r['total']), r)
        same_as_rescan('late cancel')

        # Cancelled with items left.
        r, _ = app.move(root + '/to', [c['id'] for c in app.find('many')['children']], cancel=True)
        left = len(os.listdir(root + '/many'))
        check('early cancel: cancelled, the rest left in place',
              r['cancelled'] and 0 < left == r['total'] - r['removed'] and not r['errors'], (r, left))
        same_as_rescan('early cancel')

        if other:
            r, walks = app.move(root, srcs=[away + '/copied'])
            check('other drive: only the copy is walked', r['removed'] == 1 and walks == [root + '/copied'], (r, walks))
            same_as_rescan('other drive')
    finally:
        if app:
            app.stop()
        shutil.rmtree(tmp, ignore_errors=True)
        if away:
            shutil.rmtree(away, ignore_errors=True)

    if failures:
        print('\n%d failed:' % len(failures))
        for f in failures:
            print('  ' + f[:600])
        sys.exit(1)
    print('\nAll same-drive move checks passed.')


if __name__ == '__main__':
    main()
