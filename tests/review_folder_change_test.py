#!/usr/bin/env python3
"""The check for changes since the scan, before a delete or a move, end to end.

Runs the desktop build on throwaway folders, changes something after the scan,
deletes or moves the parent folder and checks what is left. Exits 1 when any
case fails.

  python3 tests/review_folder_change_test.py build-desktop/disk-space-analyzer
"""
import os
import shutil
import sys
import tempfile
import time
import urllib.parse

from cleanup_test import App, Console, OLD

FUTURE = int(time.time()) + 3600
CHANGED, UNVERIFIED = 'changed since the scan', 'could not be checked completely'


def append(folder):
    with open(folder + '/sub/normal.bin', 'ab') as f:
        f.write(b'more')


def resize_keeping_date(folder):
    st = os.stat(folder + '/sub/normal.bin')
    append(folder)
    os.utime(folder + '/sub/normal.bin', ns=(st.st_atime_ns, st.st_mtime_ns))


def later_in_the_same_second(folder):
    st = os.stat(folder + '/sub/normal.bin')
    os.utime(folder + '/sub/normal.bin', ns=(st.st_atime_ns, st.st_mtime_ns + 1000000))


def older_date(folder):
    os.utime(folder + '/sub/normal.bin', (OLD - 86400, OLD - 86400))


def keep_folder_date(folder, change):
    st = os.stat(folder + '/sub')
    change(folder)
    os.utime(folder + '/sub', ns=(st.st_atime_ns, st.st_mtime_ns))


def replace_file(folder):
    path = folder + '/sub/normal.bin'
    st = os.stat(path)
    with open(path + '.new', 'wb') as f:
        f.write(b'y' * st.st_size)
    os.utime(path + '.new', ns=(st.st_atime_ns, st.st_mtime_ns))
    os.rename(path + '.new', path)


def add_old_file(folder):
    with open(folder + '/sub/new.bin', 'wb') as f:
        f.write(b'new')
    os.utime(folder + '/sub/new.bin', (OLD, OLD))


# name, change after the scan, the note expected (None: deleted or moved)
CASES = [
    ('untouched', lambda d: None, None),
    ('edited', append, CHANGED),
    ('resized', resize_keeping_date, CHANGED),
    ('subsecond', later_in_the_same_second, CHANGED),
    ('olderdate', older_date, CHANGED),
    ('replaced', lambda d: keep_folder_date(d, replace_file), CHANGED),
    ('added', lambda d: keep_folder_date(d, add_old_file), CHANGED),
    ('removed', lambda d: keep_folder_date(d, lambda x: os.remove(x + '/sub/normal.bin')), CHANGED),
    ('unreadable', lambda d: os.chmod(d + '/sub', 0), UNVERIFIED),
    ('scanunreadable', lambda d: os.chmod(d + '/sub', 0o755), UNVERIFIED),  # unreadable during the scan
]


def tree(folder):
    return sorted(os.path.join(d, n) for d, _, names in os.walk(folder) for n in names)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = os.path.realpath(tempfile.mkdtemp(prefix='dsa-folder-change-'))
    console = Console(root)
    failures = []
    app = None

    def check(what, ok, detail=''):
        print('%s %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            failures.append('%s %s' % (what, detail))

    def node_ids(rel):
        """Ids of the entries of a scanned folder, by name."""
        node = app.get('/api/node?id=%d' % app.get('/api/status')['root'])
        for name in rel.split('/'):
            node = app.get('/api/node?id=%d' % next(c['id'] for c in node['children'] if c['name'] == name))
        return {c['name']: c['id'] for c in node['children']}

    def move(ids, dest):
        status = app.get('/api/status')
        before = status['result']['seq']
        app.post('/api/move?ids=%s&scan=%s&dest=%s' % (
            ','.join(map(str, ids)), status['scan'], urllib.parse.quote(dest)))
        app.wait(lambda: app.get('/api/status')['result']['seq'] > before, 'the move')
        return app.get('/api/status')['result']

    try:
        os.makedirs(console.path('user/data/dest'))
        for op in ('delete', 'move'):
            for name, _, _ in CASES:
                base = 'user/data/%s/%s-%s/' % (op, op, name)
                console.file(base + 'future.bin', 5000, mtime=FUTURE)
                console.file(base + 'sub/normal.bin', 5000)
                console.file(base + 'sub/empty.bin', 0)
            os.chmod(console.path('user/data/%s/%s-scanunreadable/sub' % (op, op)), 0)
        console.file('user/data/later/moved.bin', 5000)
        console.file('user/data/later/moved/future.bin', 5000, mtime=FUTURE)
        console.file('user/data/later/moved/sub/normal.bin', 5000)
        app = App(os.path.abspath(sys.argv[1]), console)
        app.scan()

        for op in ('delete', 'move'):
            parent = console.path('user/data/' + op)
            for name, change, _ in CASES:
                change('%s/%s-%s' % (parent, op, name))
            before = {name: tree('%s/%s-%s' % (parent, op, name)) for name, _, _ in CASES}
            ids = node_ids('data/' + op)
            run = app.delete if op == 'delete' else lambda x: move(x, console.path('user/data/dest'))
            notes = run(list(ids.values())).get('notes', [])
            for name, _, expected in CASES:
                item = '%s-%s' % (op, name)
                mine = [n for n in notes if n.startswith(item + ' ')]
                if expected is None:
                    ok = not os.path.exists(parent + '/' + item) and not mine
                    if op == 'move':
                        ok = ok and len(tree(console.path('user/data/dest/' + item))) == 3
                else:
                    ok = (tree(parent + '/' + item) == before[name] and len(mine) == 1 and expected in mine[0]
                          and not os.path.exists(console.path('user/data/dest/' + item)))
                check('%s: %s' % (op, name), ok, str(notes))

        # A moved item keeps a valid record: deleting it needs no new scan, but
        # a change after the move is still seen.
        dest = console.path('user/data/dest')
        notes = app.delete([node_ids('data/dest')['move-untouched']]).get('notes', [])
        check('delete: after its move', not os.path.exists(dest + '/move-untouched') and not notes, str(notes))
        for name in ('moved.bin', 'moved'):
            move([node_ids('data/later')[name]], dest)
        append(dest + '/moved')
        ids = node_ids('data/dest')
        notes = app.delete([ids['moved.bin'], ids['moved']]).get('notes', [])
        check('delete: a file after its move', not os.path.exists(dest + '/moved.bin'), str(notes))
        check('delete: edited after its move', os.path.exists(dest + '/moved/sub/normal.bin') and len(notes) == 1
              and CHANGED in notes[0], str(notes))

        # Refused once: asking again without a new scan is refused too.
        edited = console.path('user/data/delete/delete-edited')
        notes = app.delete([node_ids('data/delete')['delete-edited']]).get('notes', [])
        check('delete: still refused before a new scan', os.path.exists(edited + '/sub/normal.bin') and notes, str(notes))
        app.scan()
        notes = app.delete([node_ids('data/delete')['delete-edited']]).get('notes', [])
        check('delete: allowed after a new scan', not os.path.exists(edited) and not notes, str(notes))
    finally:
        if app:
            app.stop()
        for d, dirs, _ in os.walk(root):
            for name in dirs:
                os.chmod(os.path.join(d, name), 0o755)
        shutil.rmtree(root, ignore_errors=True)

    if failures:
        print('\n%d failed:' % len(failures))
        for f in failures:
            print('  ' + f)
        sys.exit(1)
    print('\nAll folder change checks passed.')


if __name__ == '__main__':
    main()
