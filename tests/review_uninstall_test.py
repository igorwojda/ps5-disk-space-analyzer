#!/usr/bin/env python3
"""A game deleted together with its update, add-ons and home screen info: they
go only when the console uninstalls the game (src/tree.cpp, Deleter).

Runs the desktop build on a fake console, once for each way the uninstall can
end ($DSA_UNINSTALL_RESULT, src/uninstall.cpp), and checks what is left on the
disk and what the delete reports. Exits 1 when any check fails.

  python3 tests/review_uninstall_test.py build-desktop/disk-space-analyzer
"""
import os
import shutil
import sys
import tempfile
from multiprocessing import Pool

sys.dont_write_bytecode = True  # no __pycache__ in tests/
from cleanup_test import MIB, App, Console

GAME = 'app/CUSA91001'
UPDATE = 'patch/CUSA91001'
ADDONS = 'addcont/CUSA91001'
INFO = 'appmeta/CUSA91001'
ALL = [GAME, UPDATE, ADDONS, INFO]
# A Playden title: its app folder and the folder it was installed from.
PLAYDEN = ['app/FAKE78001', 'data/homebrew/FAKE78001']
OTHER = 'data/other'  # nothing to do with a title: always deleted

REFUSED = 'The console refused to uninstall %s (0xFFFFFFFF). Nothing of it was deleted.'
UNFINISHED = 'The console has not finished uninstalling %s yet. Scan again in a minute to check.'

# how the uninstall ends, selected, left on the disk, notes
CASES = [
    ('refuse', ALL + [OTHER], ALL, [REFUSED % 'CUSA91001']),
    ('refuse', [UPDATE + '/x.bin', INFO, GAME], ALL, [REFUSED % 'CUSA91001']),
    ('refuse', PLAYDEN, ALL + PLAYDEN, [REFUSED % 'FAKE78001']),
    ('timeout', ALL + [OTHER], [GAME, ADDONS, INFO], [UNFINISHED % 'CUSA91001']),
    ('partial', ALL + [OTHER], [], []),
    ('partial', [GAME], [ADDONS], []),
    ('', ALL + [OTHER], [], []),
    ('', [GAME], [], []),
    ('', PLAYDEN, ALL, []),
    ('', [UPDATE, ADDONS], [GAME, INFO], []),
]


def build(c):
    c.file('user/%s/app.pkg' % GAME, 4 * MIB)
    c.file('user/%s/x.bin' % UPDATE, 3 * MIB)
    c.file('user/%s/DLCAAAAAAAAAAAAA/ac.pkg' % ADDONS, 2 * MIB)
    c.file('user/%s/icon0.png' % INFO, 1 * MIB)
    for rel in PLAYDEN:
        c.file('user/%s/eboot.bin' % rel, 1 * MIB)
    c.file('user/%s/x.bin' % OTHER, 1 * MIB)


def find(app, rel):
    """The scanned item at a path below user/: its id and size."""
    node = app.get('/api/node')
    for name in rel.split('/'):
        node = app.get('/api/node?id=%d' % next(x['id'] for x in node['children'] if x['name'] == name))
    return node


def run(binary, result, selected, left, notes):
    """Returns [(what, ok, detail)]."""
    root = tempfile.mkdtemp(prefix='dsa-uninstall-')
    console = Console(os.path.realpath(root))
    app = None
    try:
        build(console)
        os.environ['DSA_UNINSTALL_RESULT'] = result
        app = App(binary, console)
        app.scan()
        roots = ALL + PLAYDEN + [OTHER]
        sizes = {rel: find(app, rel)['size'] for rel in roots}
        got = app.delete([find(app, rel)['id'] for rel in selected])

        def there(rel):
            return os.path.exists(console.path('user/' + rel))
        # What was not selected and goes with no selected title stays too.
        titles = {rel.split('/')[-1] for rel in selected if rel.startswith('app/')}
        untouched = [r for r in roots if r not in selected and r.split('/')[-1] not in titles]
        want = sorted(set(left + untouched))
        kept = [r for r in roots if there(r)]
        # Within a few bytes: a folder's own size changes as it is emptied.
        freed = sum(sizes[r] for r in roots if not there(r))
        removed = sum(not there(rel) for rel in selected)
        return [
            ('left on the disk', sorted(kept) == want, 'expected %s, got %s' % (want, sorted(kept))),
            ('nothing in what stays was deleted', all(find(app, r)['size'] == sizes[r] for r in kept), ''),
            ('notes', got['notes'] == notes, str(got['notes'])),
            ('errors', got['errors'] == len(notes), str(got['errors'])),
            ('removed', (got['removed'], got['total']) == (removed, len(selected)),
             'expected %d of %d, got %d of %d' % (removed, len(selected), got['removed'], got['total'])),
            ('freed is what left the disk', abs(got['freed'] - freed) < 4096, 'expected %d, got %d' % (freed, got['freed'])),
        ]
    finally:
        os.environ.pop('DSA_UNINSTALL_RESULT', None)
        if app:
            app.stop()
        shutil.rmtree(root, ignore_errors=True)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    binary = os.path.abspath(sys.argv[1])
    failed = 0
    # Processes, not threads: each case sets its own environment.
    with Pool(4) as pool:
        results = pool.starmap(run, [(binary, *case) for case in CASES])
    for (result, selected, _, _), checks in zip(CASES, results):
        for what, ok, detail in checks:
            print('%s %-8s %s: %s%s' % ('ok  ' if ok else 'FAIL', result or 'success', ' + '.join(selected), what,
                                        '' if ok else ' -- ' + detail))
            failed += not ok
    if failed:
        sys.exit('\n%d failed.' % failed)
    print('\nAll uninstall checks passed.')


if __name__ == '__main__':
    main()
