---
name: development
description: Rules for changing the app during development - UI text, translations, version, building and trying a change. Use when adding or changing features, fixing bugs, or editing text in web/ or src/.
---

# Development

Commands live in the [Makefile](../../../Makefile) header: `make run` serves the UI from `web/` on <http://localhost:8833/> so edits show on reload, `make ps5` builds the ELF. To try a change on the console, use the [deploy-ps5 skill](../deploy-ps5/SKILL.md).

## UI text: English only

Every text the player sees goes through `t()`, `tn()` or `N_()`, written by the rules at the top of [web/i18n.js](../../../web/i18n.js). The English text is the key.

During development, write the **English text only** and leave `web/i18n/*.json` as they are. A text missing from a language file shows in English, so the app works in every language meanwhile. The [release skill](../release/SKILL.md) fills in every language in one pass right before a release, once the text has settled; that keeps one translation per text instead of one per wording tried along the way.

Names follow one capitalization rule: settings, section headings, options, buttons, menu entries, hints-bar actions, tabs and headings in English title case ("Check for Updates", "Log Out", "Turn On / Off"); descriptions, messages, toasts, dialog titles and other sentences in sentence case, with a quoted name keeping its case ("Settings, Full Screen"). Since the English text is the key, changing a name's case renames that key in every `web/i18n/*.json` (the translation stays), and in `web/server_text.js` and `src/` when the payload sends it.

After changing text, run `node scripts/i18n.mjs check` and read only its `source:` lines: those are calls the key list cannot read (a non-literal first argument, for example), and they must be gone before the change is done. `missing:` and `unknown` lines are the expected state between releases.

## Version

`project(disk-space-analyzer VERSION X.Y.Z)` in `CMakeLists.txt` stays as it is: it is the last release, and the Release workflow owns it and bumps it in the release itself.

Every build but a release is a development build: it reports the next patch, `-dev` and its build id, for example `1.6.2-dev+3f9c2a1` after release `1.6.1` (`make version`). The build id (`make build-id`) is made from the sources, uncommitted changes included, so the same code gives the same id in every worktree. `/api/info` reports both (`version`, `build`), and `make deploy` uses the build id to skip a build the console already runs. Only the Release workflow builds a release (`make package RELEASE=1`), which reports plain `X.Y.Z`. See `scripts/build_id.py`.

## Done

A change is done when:
- `make run` shows it working in the browser (or `make ps5` builds, for payload-only changes);
- `node scripts/i18n.mjs check` prints no `source:` lines.
