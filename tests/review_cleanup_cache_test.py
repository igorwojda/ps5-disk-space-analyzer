#!/usr/bin/env python3
"""Clean Up is worked out once and kept while nothing it is based on changes.

Runs the desktop build on a fake console (as tests/cleanup_test.py) and counts
its "clean up: worked out" log lines: repeated requests must not add one, and
every change a rule looks at (installed titles, Playden's list, a package, the
saves setting, an age limit, a delete, a new scan) must show in the next
answer. Exits 1 when any case fails. Takes about 40 seconds.

  python3 tests/review_cleanup_cache_test.py build-desktop/disk-space-analyzer
"""
import json
import os
import shutil
import sys
import tempfile
import time
import urllib.parse

sys.dont_write_bytecode = True
from cleanup_test import MIB, OLD, App, Console, cid, make_sfo  # noqa: E402

DAY = 86400
FILES = 25000
GAME = 'CUSA90003'
# Not a store title ID: its name is never asked online.
NAMED = 'TEST90001'


def playden(state):
    return json.dumps({'installs': [{'install_id': 'steam-1', 'title_id': 'FAKE78001', 'state': state}]}).encode()


class Test:
    def __init__(self, binary, root):
        self.c = Console(os.path.realpath(root))
        self.failures = []
        self.build()
        self.app = App(binary, self.c)

    def build(self):
        c = self.c
        for i in range(FILES):
            p = c.path('user/data/many/%d/%d' % (i // 1000, i))
            if i % 1000 == 0:
                os.makedirs(os.path.dirname(p))
            open(p, 'wb').close()
        for title in (GAME, NAMED):
            c.pkg('user/app/%s/app.pkg' % title, cid(title, 'GAMEAAAAAAAAAAAA'), 0x1A, size=MIB)
            c.pkg('user/data/pkg/%s.pkg' % title, cid(title, 'GAMEAAAAAAAAAAAA'), 0x1A, size=MIB)
        c.file('user/patch/CUSA90007/patch.pkg', MIB)
        c.file('user/data/playden/runtime-state/installs.json', data=playden('ready'))
        c.folder('user/data/playden/staging/title-steam-1')
        c.file('user/data/playden/staging/title-steam-1/x', MIB)
        for rel in ('title-steam-1/x', 'title-steam-1'):
            os.utime(c.path('user/data/playden/staging/' + rel), (OLD, OLD))
        c.file('user/data/del.part', 2 * MIB)
        c.file('user/data/savedata_copy/old.part', 2 * MIB)
        # A dump that knows its game's name: read when its folder is shown.
        c.file('user/data/dumps/%s-app/sce_sys/param.sfo' % NAMED, data=make_sfo({'TITLE': 'Named Later'}))

    def check(self, what, ok, detail=''):
        print('%s %s' % ('ok  ' if ok else 'FAIL', what), detail if not ok else '')
        if not ok:
            self.failures.append(what)

    def runs(self):
        with open(self.c.path('app.log'), 'rb') as f:
            return f.read().count(b'clean up: worked out')

    def items(self):
        r = self.app.get('/api/cleanup')
        prefix = self.c.user + '/'
        return {x['path'][len(prefix):]: x for x in r['items']}

    def settle(self):
        """Waits until the answer is kept: files written in the last seconds
        are looked at once more after them."""
        end = time.time() + 20
        quiet, before = time.time(), self.runs()
        while time.time() - quiet < 3.5:
            if time.time() > end:
                sys.exit('Clean Up is worked out again and again')
            self.items()
            n = self.runs()
            if n != before:
                quiet, before = time.time(), n
            time.sleep(0.25)

    def run(self):
        c, app = self.c, self.app
        app.scan()
        self.settle()

        before = self.runs()
        first = self.items()
        took = []
        for _ in range(20):
            t = time.time()
            again = self.items()
            took.append((time.time() - t) * 1000)
        self.check('20 requests with nothing changed work out nothing', before > 0 and self.runs() == before and again == first)
        print('     %d files: %.1f ms median over HTTP' % (FILES, sorted(took)[10]))

        # A name that comes in shows at once, without working the list out again.
        pkg = 'data/pkg/%s.pkg' % NAMED
        self.check('a game without a name is shown by its ID', first[pkg]['reason'].startswith(NAMED + ' is installed'),
                   first[pkg]['reason'])
        nodes = app.get('/api/node')
        for name in ('data', 'dumps'):
            nodes = app.get('/api/node?id=%d' % next(x['id'] for x in nodes['children'] if x['name'] == name))
        reason = self.items()[pkg]['reason']
        self.check('its name shows once known', reason.startswith('Named Later is installed'), reason)
        self.check('a new name works out nothing', self.runs() == before)

        # Installed titles.
        patch, copy = 'patch/CUSA90007', 'data/pkg/%s.pkg' % GAME
        self.check('an update without its game is listed', patch in first)
        c.folder('user/app/CUSA90007')
        self.check('... not once its game is installed', patch not in self.items())
        self.check('an installed game\'s installer is safe', first[copy]['safe'])
        now = time.time()
        os.utime(c.path('user/app/%s/app.pkg' % GAME), (now, now))
        self.check('... not while the game is being installed', not self.items()[copy]['safe'])
        os.remove(c.path('user/app/%s/app.pkg' % GAME))
        os.symlink(c.path('user/' + copy), c.path('user/app/%s/app.pkg' % GAME))
        self.check('... never when the game runs from it', copy not in self.items())
        shutil.rmtree(c.path('user/app/' + GAME))
        self.check('... nor when the game is gone', copy not in self.items())

        # A package replaced where it is, its size and date kept.
        c.pkg('user/' + pkg, cid('CUSA90009', 'GAMEAAAAAAAAAAAA'), 0x1A, size=MIB)
        self.check('a package that became another game\'s is not listed', pkg not in self.items())

        # Playden's list.
        staging = 'data/playden/staging/title-steam-1'
        self.check('Playden staging not in use is listed', staging in first)
        c.file('user/data/playden/runtime-state/installs.json', data=playden('preparing'))
        self.check('... not once Playden installs from it', staging not in self.items())

        # The saves setting: saves are never listed, but it decides what is
        # locked, so each change is worked out again.
        for value in ('true', 'false'):
            self.settle()
            before = self.runs()
            app.post('/api/settings?' + urllib.parse.urlencode({'key': 'deleteSaves', 'value': value}))
            listed = self.items()
            self.check('deleteSaves %s is worked out again, saves stay unlisted' % value,
                       self.runs() == before + 1 and 'data/savedata_copy/old.part' not in listed)

        # Age limits, passed while the answer is kept: a day for the transfer,
        # an hour for the log.
        now = int(time.time())
        c.file('user/data/young.part', 2 * MIB, mtime=now - DAY + 9)
        c.file('user/data/busy.log', 11 * MIB, mtime=now - 3600 + 9)
        items = {x['path'][len(c.user) + 1:]: x for x in app.scan()}
        self.check('a new scan is worked out: a transfer under a day old is not listed',
                   'data/young.part' not in items and not items['data/busy.log']['safe'])
        time.sleep(max(0, now + 11 - time.time()))
        items = self.items()
        self.check('a transfer is listed once a day old', 'data/young.part' in items)
        self.check('a log is safe once an hour old', items['data/busy.log']['safe'])

        # A delete, then a forgotten scan.
        app.delete([items['data/del.part']['id']])
        self.check('a deleted item is gone', 'data/del.part' not in self.items())
        app.post('/api/forget')
        self.check('a forgotten scan lists nothing', self.items() == {})
        self.check('the same storage scanned again lists its items',
                   'data/young.part' in {x['path'][len(c.user) + 1:] for x in app.scan()})


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = tempfile.mkdtemp(prefix='dsa-cleanup-cache-')
    test = None
    try:
        test = Test(os.path.abspath(sys.argv[1]), root)
        test.run()
    finally:
        if test and hasattr(test, 'app'):
            test.app.stop()
        shutil.rmtree(root, ignore_errors=True)
    if test.failures:
        sys.exit('\n%d failed' % len(test.failures))
    print('\nAll Clean Up cache checks passed.')


if __name__ == '__main__':
    main()
