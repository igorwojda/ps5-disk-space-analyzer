"""Both interactive scans and reports must finish one walk before starting the other."""
import sys
import tempfile
from pathlib import Path
from urllib.parse import quote

from cleanup_test import App, Console

for report in (False, True):
    with tempfile.TemporaryDirectory() as root:
        console = Console(root)
        console.folder('user/items')
        app = App(sys.argv[1], console)
        try:
            path = quote(console.user)
            if report:
                app.post('/api/report/start?paths=' + path)
                app.wait(lambda: app.get('/api/report/status')['state'] == 'ready', 'report')
            else:
                app.scan()
                previous = app.get('/api/status')['scan']
                app.post('/api/scan?path=' + path)
                app.post('/api/cancel')
                app.wait(lambda: app.get('/api/status')['phase'] == 'ready', 'cancel')
                assert app.get('/api/status')['scan'] == previous
        finally:
            app.stop()
        log = Path(root, 'app.log').read_text()
        if report:
            assert log.index('games counted:') < log.index('report scan:'), log
        else:
            assert log.index('scan done:') < log.index('games: counting '), log
