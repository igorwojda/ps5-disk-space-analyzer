"""Checking one drive never lists unrelated mounts or accepts arbitrary folders."""
import os
import sys
import tempfile
from urllib.parse import quote

from cleanup_test import App, Console

with tempfile.TemporaryDirectory() as root:
    console = Console(root)
    nested = console.folder('user/a folder')
    app = App(sys.argv[1], console)
    try:
        def lookup(path):
            return app.get('/api/storages?path=' + quote(path))

        assert len(app.get('/api/storages')) > 1
        assert [s['path'] for s in lookup(console.user)] == [console.user]
        assert lookup(nested) == []
        os.rename(console.user, console.user + '-removed')
        assert lookup(console.user) == []
        assert app.get('/api/storages')
    finally:
        app.stop()
