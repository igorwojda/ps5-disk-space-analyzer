---
name: development
description: Rules for changing the app during development - UI text, translations, version, building and trying a change. Use when adding or changing features, fixing bugs, or editing text in web/ or src/.
---

# Development

Commands live in the [Makefile](../../../Makefile) header: `make run` serves the UI from `web/` on <http://localhost:8833/> so edits show on reload, `make ps5` builds the ELF. To try a change on the console, use the [deploy-ps5 skill](../deploy-ps5/SKILL.md).

## UI text

Follow **iw:translations**: English only during development, every language filled in at release. This project's specifics:

- Every text the player sees goes through `t()`, `tn()` or `N_()`, written by the rules at the top of [web/i18n.js](../../../web/i18n.js). The English text is the key; language files are `web/i18n/<code>.json`.
- Names follow one capitalization rule: settings, section headings, options, buttons, menu entries, hints-bar actions, tabs and headings in English title case ("Check for Updates", "Log Out", "Turn On / Off"); descriptions, messages, toasts, dialog titles and other sentences in sentence case, with a quoted name keeping its case ("Settings, Full Screen"). Since the English text is the key, changing a name's case renames that key in every `web/i18n/*.json` (the translation stays), and in `web/server_text.js` and `src/` when the payload sends it.
- The check is `node scripts/i18n.mjs check`. During development read only its `source:` lines: calls the key list cannot read (a non-literal first argument, for example). They must be gone before the change is done. `missing:` and `unknown` lines are the expected state between releases.

## Version

Follow the version rule of **iw:create-release**: `project(disk-space-analyzer VERSION X.Y.Z)` in `CMakeLists.txt` is the last release and only the Release workflow bumps it.

Every build but a release reports the next patch, a prerelease tag and its build id: `-local` on your machine and `-dev` on CI (the `CI` environment variable set), for example `1.6.2-local+3f9c2a1` or `1.6.2-dev+3f9c2a1` after release `1.6.1` (`make version`). Both are development builds: they show the build time and sort before the release (`1.6.2-dev < 1.6.2-local < 1.6.2`). The build id (`make build-id`) is made from the sources, uncommitted changes included, so the same code gives the same id in every worktree. `/api/info` reports both (`version`, `build`), and `make deploy` uses the build id to skip a build the console already runs. Only the Release workflow builds a release (`make package RELEASE=1`), which reports plain `X.Y.Z`. See `scripts/build_id.py`.

## Done

A change is done when:
- `make run` shows it working in the browser (or `make ps5` builds, for payload-only changes);
- `node scripts/i18n.mjs check` prints no `source:` lines.
