# Vendored code

Third-party code copied into this repository, so the project builds from a
plain `git clone` even if an upstream repository changes or disappears.

Do not edit files in these folders. Local changes live in `patches/` and are
applied at build time, so the copies stay identical to upstream and can be
replaced on update.

## browser-fullscreen

|              |                                                                                   |
|--------------|-----------------------------------------------------------------------------------|
| Upstream     | https://github.com/owendswang/ps5-web-browser-fullscreen                          |
| Author       | owendswang                                                                        |
| License      | GPLv3 (`browser-fullscreen/LICENSE`)                                              |
| Version      | tag `v0.1b`, commit `371a5dfa4ca427ae6187e3138e0e0eba04625362` (2026-11-13)       |
| Local patch  | `patches/browser-fullscreen-embed.patch`, applied by `CMakeLists.txt`             |
| Used for     | Only `src/*.c` and `src/*.h`. The upstream `hermes` submodule is not needed.      |

The upstream `src/vendor/hermes` submodule pointer is removed from the copy:
with no `.gitmodules` entry for it, `actions/checkout` fails with
`No url found for submodule path`.

Added with `git subtree --squash`. To update to a newer upstream tag:

```sh
git subtree pull --prefix=vendor/browser-fullscreen \
  https://github.com/owendswang/ps5-web-browser-fullscreen.git <tag> --squash \
  -m "Update ps5-web-browser-fullscreen to <tag>"
```

Then:

1. Update the version row above.
1. If the pull brought the submodule pointer back, remove it: `git rm --cached vendor/browser-fullscreen/src/vendor/hermes`
2. Check the patch still applies: `patch --dry-run -p1 -d vendor/browser-fullscreen/src -i "$PWD/patches/browser-fullscreen-embed.patch"`
3. Rebuild with `make package`, then test full screen on the console.

If the upstream repository is gone, the copy here is the reference. Check
GitHub forks of the repository for newer versions.
