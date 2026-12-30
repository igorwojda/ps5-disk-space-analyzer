"""Log the start before loading identity or opening the listener."""
import sys
import tempfile
from pathlib import Path

from cleanup_test import App, Console

with tempfile.TemporaryDirectory() as root:
    console = Console(root)
    console.folder('user')
    app = App(sys.argv[1], console)
    app.stop()
    log = Path(root, 'app.log').read_text()
    offset = 0
    for stage in ('entered main', 'start, pid', 'startup: loading settings', 'appInstallId ',
                  'startup: finding a free port', 'startup: initializing API',
                  'startup: checking launcher', 'listening on port'):
        offset = log.index(stage, offset) + len(stage)
