#!/usr/bin/env python3
"""An update and a delete or move never run at once (src/api.cpp), end to end.

Runs the desktop build on a temporary folder with a fake Payload Manager
($DSA_PLDMGR) that holds its answers, so the update stays in one step while
deletes and moves are asked for. Exits 1 when any case fails.

  make desktop
  python3 tests/review_update_busy_test.py build-desktop/disk-space-analyzer
"""
import http.server
import json
import os
import shutil
import sys
import tempfile
import threading
import urllib.error
import urllib.parse

sys.dont_write_bytecode = True  # leave no __pycache__ in tests/
from cleanup_test import App, Console  # noqa: E402

WAIT_UPDATE = 'Wait for the update to finish, then try again'
WAIT_OPERATION = 'Wait for the delete or move to finish, then update'
MANY = 20000  # files, so a delete still runs when the next request arrives


class PayloadManager:
    """Has version 99.0.0 of the app. "update" and "launch" answer only after
    release(), with an error when it is given one."""

    def __init__(self):
        self.gates = {'update': threading.Event(), 'launch': threading.Event()}
        self.asked = {'update': threading.Event(), 'launch': threading.Event()}
        self.errors = {}
        pm = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def answer(self):
                call = urllib.parse.urlparse(self.path).path.rsplit('/', 1)[-1]
                body = {'ok': True}
                if call == 'info':
                    body['enabled'] = True
                elif call == 'status':
                    body['slots'] = [{'slot': 'test', 'kind': 'repo', 'updatable': True, 'latest_version': '99.0.0'}]
                elif call in pm.gates:
                    pm.asked[call].set()
                    pm.gates[call].wait(60)
                    error = pm.errors.get(call)
                    body = {'ok': False, 'error': error} if error else \
                        {'ok': True, 'updated': True, 'slot': 'test', 'version': '99.0.0'}
                raw = json.dumps(body).encode()
                self.send_response(200)
                self.send_header('Content-Length', str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            do_GET = do_POST = answer

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.server.daemon_threads = True
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.address = '127.0.0.1:%d' % self.server.server_address[1]

    def hold(self):
        for call in self.gates:
            self.gates[call].clear()
            self.asked[call].clear()
        self.errors = {}

    def release(self, call, error=None):
        self.errors[call] = error
        self.gates[call].set()

    def stop(self):
        for gate in self.gates.values():
            gate.set()
        self.server.shutdown()
        self.server.server_close()


def ask(app, path):
    """POST: the HTTP status and the error text ("" when it was accepted)."""
    try:
        app.post(path)
        return 200, ''
    except urllib.error.HTTPError as e:
        return e.code, json.load(e).get('error', '')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    binary = os.path.abspath(sys.argv[1])
    root = tempfile.mkdtemp(prefix='dsa-update-busy-')
    console = Console(os.path.realpath(root))
    failures = []
    pm = app = None

    def check(what, ok, got=''):
        print('%s %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            failures.append('%s: got %s' % (what, got))

    try:
        for name in ('delete', 'move', 'after_update', 'after_launch'):
            console.file('user/data/box/%s.bin' % name, 4096)
        console.folder('user/data/dest')
        for i in range(MANY):
            console.file('user/data/box/many/%d' % i)

        pm = PayloadManager()
        os.environ['DSA_PLDMGR'] = pm.address
        # Release notes come from GitHub: a dead proxy keeps the test offline.
        os.environ['https_proxy'] = 'http://127.0.0.1:9'
        app = App(binary, console)
        app.scan()

        def children(node_id=None):
            node = app.get('/api/node' + ('?id=%s' % node_id if node_id else ''))
            return {c['name']: c['id'] for c in node['children']}

        box = children(children(children()['data'])['box'])
        scan = app.get('/api/status')['scan']
        dest = console.path('user/data/dest')

        def delete(name):
            return ask(app, '/api/delete?ids=%s&scan=%s' % (box[name], scan))

        def move(name):
            return ask(app, '/api/move?ids=%s&scan=%s&dest=%s' % (box[name], scan, urllib.parse.quote(dest)))

        def install():
            return ask(app, '/api/update/install')

        def update_state(*states):
            app.wait(lambda: (app.get('/api/update') or {}).get('state') in states, 'update state %s' % (states,))

        def ready():
            app.wait(lambda: (app.get('/api/status') or {}).get('phase') == 'ready', 'the operation to end')

        def refused(step):
            for what, start, name in (('delete', delete, 'delete'), ('move', move, 'move')):
                got = start(name)
                ready()
                kept = os.path.exists(console.path('user/data/box/%s.bin' % name))
                check('%s: %s is refused' % (step, what), got == (409, WAIT_UPDATE) and kept, got)

        for name in ('delete', 'move', 'after_update', 'after_launch'):
            box[name] = box[name + '.bin']
        app.get('/api/update?check=manual')
        update_state('available')

        # The update first: held while Payload Manager downloads.
        check('update starts', install() == (200, ''))
        pm.asked['update'].wait(30)
        refused('downloading')
        pm.release('update', 'download_failed')
        update_state('failed')
        got = delete('after_update')
        check('download failed: delete starts', got == (200, ''), got)
        ready()

        # Held while the new version is started too.
        pm.hold()
        check('update starts again', install() == (200, ''))
        pm.release('update')
        pm.asked['launch'].wait(30)
        refused('installing')
        pm.release('launch', 'launch_failed')
        update_state('failed')
        got = move('after_launch')
        check('launch failed: move starts', got == (200, ''), got)
        ready()
        check('launch failed: the item was moved', os.path.exists(os.path.join(dest, 'after_launch.bin')))

        # The delete first.
        pm.hold()
        got = delete('many')
        check('large delete starts', got == (200, ''), got)
        got = install()
        check('deleting: update is refused', got == (409, WAIT_OPERATION), got)
        check('deleting: Payload Manager was not asked', not pm.asked['update'].is_set())
        ready()
        got = install()
        check('delete ended: update starts', got == (200, ''), got)

        # The new version started: this copy stops.
        pm.release('update')
        pm.release('launch')
        try:
            code = app.proc.wait(30)
        except Exception as e:
            code = e
        check('update installed: this copy stops', code == 0, code)
    finally:
        if app:
            app.stop()
        if pm:
            pm.stop()
        shutil.rmtree(root, ignore_errors=True)

    if failures:
        print('\n%d failed:' % len(failures))
        for f in failures:
            print('  ' + f)
        sys.exit(1)
    print('\nAll update and delete/move checks passed.')


if __name__ == '__main__':
    main()
