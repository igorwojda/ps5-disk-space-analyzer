#!/usr/bin/env python3
"""A report that waits for game names keeps its drive when another device forgets the scan.

Runs the desktop build on temporary folders. Its HTTPS goes to a local proxy
that holds every request until told otherwise, so names stay pending for as
long as a case needs and nothing reaches the internet. Exits 1 when any case fails.

  python3 tests/review_report_forget_test.py build-desktop/disk-space-analyzer
"""
import http.client
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

NAMES_HOST = 'prosperopatches.com'


class HoldingProxy:
    """Accepts CONNECT and answers 503 only once released: names are pending until then."""

    def __init__(self):
        self.asked = threading.Event()
        self.released = threading.Event()
        self.sock = socket.create_server(('127.0.0.1', 0))
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self.hold, args=(conn,), daemon=True).start()

    def hold(self, conn):
        with conn:
            try:
                if NAMES_HOST.encode() in conn.recv(4096):
                    self.asked.set()
                self.released.wait()
                conn.sendall(b'HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\n\r\n')
            except OSError:
                pass  # the app stopped first

    def close(self):
        self.released.set()
        self.sock.close()


class Client:
    """One device: its own connection to the app."""

    def __init__(self, port):
        self.conn = http.client.HTTPConnection('127.0.0.1', port, timeout=10)

    def request(self, method, path, /, **query):
        if query:
            path += '?' + urllib.parse.urlencode(query)
        try:
            self.conn.request(method, path, headers={'X-DSA': '1'})
            res = self.conn.getresponse()
            return res.status, res.read().decode()
        finally:
            self.conn.close()

    def get(self, path):
        return json.loads(self.request('GET', path)[1])

    def post(self, path, /, **query):
        status, body = self.request('POST', path, **query)
        assert status == 200, '%s: %d %s' % (path, status, body)
        return json.loads(body)


class App:
    def __init__(self, binary, tmp):
        self.proxy = HoldingProxy()
        self.first = os.path.join(tmp, 'first')
        self.second = os.path.join(tmp, 'second')
        # A folder named by a store title: its name is asked online.
        for path in (os.path.join(self.first, 'PPSA99999', 'scanned.bin'),
                     os.path.join(self.second, 'other-drive.bin')):
            os.makedirs(os.path.dirname(path))
            with open(path, 'wb') as f:
                f.write(b'x' * 65536)
        home = os.path.join(tmp, 'home')
        os.makedirs(home)
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        env = {k: v for k, v in os.environ.items() if k.lower() not in ('no_proxy', 'all_proxy', 'https_proxy')}
        env.update(HOME=home, DSA_CONSOLE_ROOT=tmp, https_proxy='http://127.0.0.1:%d' % self.proxy.port)
        self.proc = subprocess.Popen([binary, '--port', str(self.port), self.first, self.second],
                                     cwd=home, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.a, self.b = Client(self.port), Client(self.port)

    def stop(self):
        self.proxy.close()
        self.proc.terminate()
        try:
            self.proc.wait(10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()

    def wait(self, ok, what, seconds=20):
        end = time.time() + seconds
        while time.time() < end:
            assert self.proc.poll() is None, 'the app stopped while waiting for ' + what
            try:
                if ok():
                    return
            except OSError:
                pass  # not listening yet
            time.sleep(0.05)
        raise AssertionError('timed out waiting for ' + what)

    def pending_report(self, *paths):
        """Device A scans the first drive and starts a report, which then waits for names."""
        self.wait(lambda: self.a.get('/api/storages'), 'the app to start')
        self.a.post('/api/scan', path=self.first)
        self.wait(lambda: self.a.get('/api/status')['phase'] == 'ready', 'the scan')
        # On disk only after the scan: a report that has it scanned the drive again.
        with open(os.path.join(self.first, 'after-scan.bin'), 'wb') as f:
            f.write(b'x' * 65536)
        self.a.post('/api/report/start', paths='\n'.join(paths))
        assert self.proxy.asked.wait(10), 'the name was not asked online'
        assert self.a.get('/api/report/status')['state'] == 'games', 'the report did not wait for names'

    def forget(self):
        """Device B goes back to Home."""
        self.b.post('/api/forget')
        assert self.b.get('/api/status')['phase'] == 'idle', 'the scan was not forgotten'
        assert self.a.get('/api/report/status')['state'] == 'games', 'the report stopped waiting for names'

    def finished_report(self):
        self.proxy.released.set()
        self.wait(lambda: self.a.get('/api/report/status')['state'] == 'ready', 'the report')
        status, html = self.a.request('GET', '/api/report')
        assert status == 200, 'the report answered %d' % status
        return html

    def can_scan(self):
        self.b.post('/api/scan', path=self.second)
        self.wait(lambda: self.b.get('/api/status')['phase'] == 'ready', 'the next scan')


def forgotten_drive_is_reported(app):
    app.pending_report(app.first)
    app.forget()
    html = app.finished_report()
    assert 'scanned.bin' in html, 'the forgotten drive is missing from the report'
    assert 'after-scan.bin' not in html, 'the drive was scanned again'
    app.can_scan()


def other_drives_still_follow(app):
    app.pending_report(app.first, app.second)
    app.forget()
    html = app.finished_report()
    assert 'scanned.bin' in html, 'the forgotten drive is missing from the report'
    assert 'other-drive.bin' in html, 'the second drive is missing from the report'
    app.can_scan()


def cancel_after_forget(app):
    app.pending_report(app.first)
    app.forget()
    app.a.post('/api/report/cancel')
    assert app.a.get('/api/report/status')['state'] == 'idle', 'the report was not cancelled'
    app.can_scan()


def report_without_forget(app):
    app.pending_report(app.first)
    for route in ('/api/move', '/api/delete'):
        status, _ = app.b.request('POST', route)
        assert status == 409, (route, status)
    html = app.finished_report()
    assert 'scanned.bin' in html, 'the drive is missing from the report'
    assert app.b.get('/api/status')['phase'] == 'ready', 'the report took the scan from the app'


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    binary = os.path.abspath(sys.argv[1])
    failed = 0
    for case in (forgotten_drive_is_reported, other_drives_still_follow, cancel_after_forget, report_without_forget):
        with tempfile.TemporaryDirectory(prefix='dsa-report-forget-') as tmp:
            app = App(binary, os.path.realpath(tmp))
            try:
                case(app)
                print('ok   ' + case.__name__)
            except (AssertionError, OSError) as e:
                failed += 1
                print('FAIL %s: %s' % (case.__name__, e))
            finally:
                app.stop()
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
