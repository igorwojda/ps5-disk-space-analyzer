#!/usr/bin/env python3
"""Sizes of hard-linked files: in the Games tab (GameScanner in src/games.cpp)
and after a delete or move (RecountHardLinks in src/tree.cpp), end to end.

A file with two names is counted at one of them. Deletes each name first, then
the other, and checks that the file's bytes stay in the totals until its last
name goes. Every tree must also match a new scan. Exits 1 when any case fails.

  python3 tests/review_link_size_test.py build-desktop/disk-space-analyzer
"""
import os
import shutil
import sys
import tempfile
import urllib.parse

from cleanup_test import App, Console

SIZE = 16 * 1024
failures = []


def check(what, ok, detail=''):
    print('%s %s%s' % ('ok  ' if ok else 'FAIL', what, '' if ok else ' -- ' + str(detail)))
    if not ok:
        failures.append(what)


def tree(app):
    """{path relative to user/: node} of the whole scanned tree, '' the root."""
    out = {}

    def walk(node_id, rel):
        n = app.get('/api/node?id=%d' % node_id)
        out[rel] = {'id': node_id, 'size': n['size'], 'order': [c['size'] for c in n['children']]}
        for c in n['children']:
            path = (rel + '/' if rel else '') + c['name']
            if c.get('dir'):
                walk(c['id'], path)
            else:
                out[path] = {'id': c['id'], 'size': c['size'], 'order': []}
    walk(app.get('/api/status')['root'], '')
    return out


def folders_add_up(app, t, what):
    """Biggest first in every folder, and the totals a new scan finds."""
    check(what + ': folders list the biggest first',
          all(n['order'] == sorted(n['order'], reverse=True) for n in t.values()))
    app.scan()
    new = tree(app)
    # Deleting or adding a name may resize the folder itself, so compare what is in it.
    def files(x):
        return sum(n['size'] for p, n in x.items() if p.endswith('.bin'))
    check(what + ': files add up to what a new scan finds', files(t) == files(new), (files(t), files(new)))


def move(app, node_id, dest):
    s = app.get('/api/status')
    app.post('/api/move?ids=%d&scan=%s&dest=%s' % (node_id, s['scan'], urllib.parse.quote(dest)))
    app.wait(lambda: (lambda n: n and n['phase'] == 'ready' and n['result']['seq'] > s['result']['seq'])(
        app.get('/api/status')), 'the move')


def pair(c, top):
    """One 16 KiB file named in two folders, and a smaller file beside each."""
    names = ['data/%s/a/one.bin' % top, 'data/%s/b/two.bin' % top]
    c.file('user/' + names[0], SIZE)
    c.folder('user/data/%s/b' % top)
    os.link(c.path('user/' + names[0]), c.path('user/' + names[1]))
    c.file('user/data/%s/a/small.bin' % top, 4096)
    c.file('user/data/%s/b/small.bin' % top, 4096)
    return names


def counted_first(t, names):
    return sorted(names, key=lambda n: -t[n]['size'])


def delete_both(app, c, top, counted):
    """Deletes the counted name first, or the other one, then the name left."""
    what = 'delete the %s name' % ('counted' if counted else 'uncounted')
    names = pair(c, top)
    app.scan()
    t = tree(app)
    order = counted_first(t, names)
    check(what + ': the scan counts the file once', [t[n]['size'] for n in order] == [SIZE, 0])
    if not counted:
        order.reverse()
    first, last = order
    parents = ['', 'data', 'data/' + top]
    r = app.delete([t[first]['id']])
    after = tree(app)
    check(what + ' first: nothing is freed', r['freed'] == 0 and r['removed'] == 1, r)
    check(what + ' first: the name left has the bytes', after[last]['size'] == SIZE, after[last])
    check(what + ' first: totals stay', all(after[p]['size'] == t[p]['size'] for p in parents),
          [(p, t[p]['size'], after[p]['size']) for p in parents])
    gone, kept = os.path.dirname(first), os.path.dirname(last)
    moved = SIZE if counted else 0
    check(what + ' first: the bytes are in the folder of the name left',
          after[gone]['size'] == t[gone]['size'] - moved and after[kept]['size'] == t[kept]['size'] + moved)
    biggest = [x['size'] for x in app.get('/api/biggest?type=name&q=' + os.path.basename(last))]
    check(what + ' first: Biggest Files lists the name left', SIZE in biggest, biggest)
    r = app.delete([after[last]['id']])
    end = tree(app)
    check(what + ' first, then the last: the bytes are freed', r['freed'] == SIZE, r)
    check(what + ' first, then the last: totals shrink by them once',
          all(end[p]['size'] == t[p]['size'] - SIZE for p in parents),
          [(p, t[p]['size'], end[p]['size']) for p in parents])
    folders_add_up(app, end, what + ' first, then the last')


def games_count_once(app, c):
    """A file with two names in one game, in one folder or two, is counted once
    for it; another game with a name of it counts it too."""
    c.file('user/app/CUSA90001/data.bin', SIZE)
    os.link(c.path('user/app/CUSA90001/data.bin'), c.path('user/app/CUSA90001/same.bin'))
    c.file('user/app/CUSA90002/data.bin', SIZE)
    c.folder('user/data/homebrew')
    os.link(c.path('user/app/CUSA90002/data.bin'), c.path('user/data/homebrew/CUSA90002-dump.bin'))
    c.file('user/app/CUSA90003/data.bin', SIZE)
    c.folder('user/app/CUSA90004')
    os.link(c.path('user/app/CUSA90003/data.bin'), c.path('user/app/CUSA90004/data.bin'))
    app.scan()
    games = {}

    def counted():
        r = app.get('/api/games')
        if r and r['state'] == 'ready':
            games.update((g['id'], g) for g in r['games'])
        return bool(games)
    app.wait(counted, 'the games')

    def files(title):  # without the folder itself, which has a size on some file systems
        st = os.lstat(c.path('user/app/' + title))
        return games[title]['size'] - (st.st_blocks * 512 or st.st_size)
    check('games: two names in one folder count once', files('CUSA90001') == SIZE, games['CUSA90001'])
    check('games: two names in two folders of a game count once', files('CUSA90002') == SIZE, games['CUSA90002'])
    check('games: a game\'s total is the sum of its folders',
          all(g['size'] == sum(p['size'] for p in g['parts']) for g in games.values()), games)
    check('games: both names are listed as files', games['CUSA90001']['files'] == 2, games['CUSA90001'])
    check('games: each of two games counts the file they share',
          files('CUSA90003') == SIZE and files('CUSA90004') == SIZE, (games['CUSA90003'], games['CUSA90004']))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = tempfile.mkdtemp(prefix='dsa-links-')
    c = Console(os.path.realpath(root))
    c.folder('user/data')
    app = None
    try:
        app = App(os.path.abspath(sys.argv[1]), c)
        games_count_once(app, c)
        delete_both(app, c, 'counted', True)
        delete_both(app, c, 'uncounted', False)

        # Both names in one delete.
        names = pair(c, 'both')
        app.scan()
        t = tree(app)
        r = app.delete([t[n]['id'] for n in names])
        after = tree(app)
        check('delete both at once: the bytes are freed once',
              r['freed'] == SIZE and after['']['size'] == t['']['size'] - SIZE, r)

        # The folder of the counted name.
        names = pair(c, 'folder')
        app.scan()
        t = tree(app)
        first, last = counted_first(t, names)
        app.delete([t[os.path.dirname(first)]['id']])
        after = tree(app)
        check('delete the counted name\'s folder: the name left has the bytes', after[last]['size'] == SIZE, after[last])
        folders_add_up(app, after, 'delete the counted name\'s folder')

        # Moving a name scans the destination anew: still counted once.
        for counted in (True, False):
            top = 'move%d' % counted
            what = 'move the %s name' % ('counted' if counted else 'uncounted')
            names = pair(c, top)
            c.folder('user/data/%s/dest' % top)
            app.scan()
            t = tree(app)
            first, last = counted_first(t, names)
            name = first if counted else last
            move(app, t[name]['id'], c.path('user/data/%s/dest' % top))
            after = tree(app)
            both = [after['data/%s/dest/%s' % (top, os.path.basename(name))]['size'],
                    after[last if counted else first]['size']]
            check(what + ': counted once', sorted(both) == [0, SIZE], both)
            folders_add_up(app, after, what)
    finally:
        if app:
            app.stop()
        shutil.rmtree(root, ignore_errors=True)

    if failures:
        sys.exit('\n%d failed' % len(failures))
    print('\nAll hard link size checks passed.')


if __name__ == '__main__':
    main()
