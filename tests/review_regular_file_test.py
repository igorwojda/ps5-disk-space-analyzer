#!/usr/bin/env python3
"""What the scanned tree says about an item a delete or move left in place.

Runs the desktop build on a temporary folder and checks /api/node after a
delete skipped a changed file and after a move hit a name that already exists:
type, file count, size, time and error flag must match the disk. Exits 1 when
any case fails.

  python3 tests/review_regular_file_test.py build-desktop/disk-space-analyzer
"""
import os
import shutil
import sys
import tempfile
import time

sys.dont_write_bytecode = True  # no tests/__pycache__
from cleanup_test import App, Console, MIB, OLD

failures = []


def check(what, ok, detail=''):
    print('%s %s%s' % ('ok  ' if ok else 'FAIL', what, '' if ok else ' -- %s' % (detail,)))
    if not ok:
        failures.append(what)


def disk_bytes(path):
    st = os.lstat(path)
    return st.st_blocks * 512 or st.st_size  # as DiskBytes() in src/platform.cpp


def node(app, rel):
    """The list row of an item (path relative to the scanned folder), and its folder's."""
    row = folder = app.get('/api/node')
    for name in rel.split('/'):
        folder = app.get('/api/node?id=%d' % row['id'])
        row = next(c for c in folder['children'] if c['name'] == name)
    return row, folder


def move(app, ids, dest):
    status = app.get('/api/status')
    before = status['result']['seq']
    app.post('/api/move?ids=%s&scan=%s&dest=%s' % (','.join(map(str, ids)), status['scan'], dest))
    app.wait(lambda: (app.get('/api/status') or status)['result']['seq'] > before, 'the move')
    return app.get('/api/status')['result']


def check_file(app, console, what, rel, was):
    path = console.path('user/' + rel)
    row, folder = node(app, rel)
    st = os.lstat(path)
    check(what + ': keeps its id', row['id'] == was['id'], row)
    check(what + ': still a file', row['dir'] is False, row)
    check(what + ': counts as one file', row['files'] == 1, row)
    check(what + ': no error', row['error'] is False, row)
    check(what + ': size on disk', row['size'] == disk_bytes(path), row)
    check(what + ': time on disk', row['mtime'] == int(st.st_mtime), (row, st.st_mtime))
    check(what + ': its folder counts its files', folder['files'] == sum(c['files'] for c in folder['children']),
          folder)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = tempfile.mkdtemp(prefix='dsa-regular-file-')
    console = Console(os.path.realpath(root))
    app = None
    locked = console.path('user/data/src/locked')
    try:
        for rel in ('del/changed.bin', 'del/other.bin', 'src/clash.bin', 'src/changed.bin', 'dest/clash.bin',
                    'src/locked/inside.bin', 'dest/locked/x.bin', 'linked/inside.bin'):
            console.file('user/data/' + rel, MIB)
        console.folder('user/data/dest/link')
        os.symlink(console.path('user/data/linked'), console.path('user/data/src/link'))
        os.chmod(locked, 0)  # unreadable while it is scanned
        app = App(os.path.abspath(sys.argv[1]), console)
        app.scan()
        os.chmod(locked, 0o755)

        # File times count whole seconds: date the writes later than the scan.
        later = int(time.time()) + 2

        def write(rel):
            with open(console.path('user/' + rel), 'ab') as f:
                f.write(b'x' * MIB)
            os.utime(console.path('user/' + rel), (later, later))

        # A delete that skips a file changed since the scan.
        rel = 'data/del/changed.bin'
        was, folder_was = node(app, rel)
        write(rel)
        result = app.delete([was['id']])
        check('skipped delete: kept with a note', os.path.exists(console.path('user/' + rel)) and result['notes'],
              result)
        check_file(app, console, 'skipped delete', rel, was)
        folder = node(app, rel)[1]
        check('skipped delete: the folder keeps its scanned time', folder['mtime'] == folder_was['mtime'], folder)

        # Moves to a folder that already has the name, of a file written since the scan.
        dest = console.path('user/data/dest')
        rel = 'data/src/clash.bin'
        was = node(app, rel)[0]
        write(rel)
        result = move(app, [was['id']], dest)
        check('conflicting move: kept', os.path.exists(console.path('user/' + rel)) and result['errors'] == 1, result)
        check_file(app, console, 'conflicting move', rel, was)
        check_file(app, console, 'conflicting move, the file in the way', 'data/dest/clash.bin',
                   node(app, 'data/dest/clash.bin')[0])

        # A move that skips a changed file.
        rel = 'data/src/changed.bin'
        was = node(app, rel)[0]
        write(rel)
        result = move(app, [was['id']], dest)
        check('skipped move: kept with a note', os.path.exists(console.path('user/' + rel)) and result['notes'],
              result)
        check_file(app, console, 'skipped move', rel, was)

        # A link to a folder is one file, never the folder it points to.
        was = node(app, 'data/src/link')[0]
        move(app, [was['id']], dest)
        check_file(app, console, 'conflicting move of a link', 'data/src/link', was)

        # A folder that could not be read by the scan, but can be now.
        was = node(app, 'data/src/locked')[0]
        if os.geteuid() != 0:  # root reads everything
            check('unreadable folder: error after the scan', was['error'] is True, was)
        move(app, [was['id']], dest)
        row = node(app, 'data/src/locked')[0]
        check('readable again: error gone, contents counted',
              row['dir'] and not row['error'] and row['files'] == 1 and row['size'] >= MIB, row)
    finally:
        if app:
            app.stop()
        if os.path.isdir(locked):
            os.chmod(locked, 0o755)
        shutil.rmtree(root, ignore_errors=True)
    if failures:
        sys.exit('\n%d failed' % len(failures))
    print('\nAll regular file refresh checks passed.')


if __name__ == '__main__':
    main()
