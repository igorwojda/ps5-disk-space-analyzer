---
name: release
description: Release a new version of the app through the Release GitHub Actions workflow. Use when asked to release, publish or cut a version, bump the version, or write release notes.
---

# Release

A release is one run of the **Release** workflow ([.github/workflows/release.yml](../../../.github/workflows/release.yml)). The workflow is the only release path: it bumps the version in `CMakeLists.txt`, commits it to `main`, builds the ELF on CI and creates the GitHub release with `disk-space-analyzer-vX.Y.Z.elf` attached. Version commits, tags, ELF uploads and `gh release create` all belong to the workflow; a hand-made release skips the CI build and drifts from the version in `CMakeLists.txt`.

Two gates come before the workflow runs: **translations complete** (step 2) and **version verified** (step 3). Each one passes on `origin/main`, not on a local branch. Every run is either a **normal** release (published, the default) or a **draft** ([Draft mode](#draft-mode)); the user picks which in step 3, every time.

## Steps

1. **Check `main` is ready.** Everything to release is pushed to `origin/main`, and the latest **Build** run on `main` is green: `gh run list --workflow build.yml --branch main -L 1`. Done when the run shows `success`.

2. **Gate: translations complete.** Development adds English text only ([development skill](../development/SKILL.md)), so the release is where every language catches up. Run on a fresh `origin/main`:

   ```sh
   node scripts/i18n.mjs check
   ```

   Exit code 0 means every language is complete: go to step 3. Otherwise fill them in:

   1. Branch from `origin/main`: `git switch -c translations-<yyyy-mm-dd> origin/main`.
   2. Run `node scripts/i18n.mjs prune` to drop texts the source no longer has.
   3. Translate every `missing:` line into each `web/i18n/<code>.json`, and fix every other problem `check` lists. Follow the rules at the top of [web/i18n.js](../../../web/i18n.js): `{placeholders}` and `**bold**` kept, button names (Cross, Circle, Square, Triangle) unchanged, plural entries as objects with the language's plural categories. `node scripts/i18n.mjs keys` shows where each text is used, for context. Write the text as a native speaker would, matching the tone of the file's existing entries. Write names (settings, options, buttons, menu entries, hints-bar actions, tabs, headings) the way the PS5 system software does in that language: title case where its UI uses it, its own convention otherwise (German capitalizes nouns only; French, Spanish and Polish keep sentence case), one style per language.
   4. Run `check` again until it exits 0.
   5. Commit (`Translate the texts added since vX.Y.Z`), push, and open a PR. `main` takes changes only through a PR whose **Build PS5 payload** check passed: `gh pr checks --watch`, then `gh pr merge --squash --delete-branch`.

   Done when `node scripts/i18n.mjs check` exits 0 on the updated `origin/main` and its Build run is green.

3. **Gate: version verified.** The workflow bumps the version in `CMakeLists.txt` on `main`. Read it and check whether it has a release (a draft counts):

   ```sh
   git fetch --tags origin
   git show origin/main:CMakeLists.txt | grep '^project('
   gh release view vX.Y.Z --json tagName,isDraft
   ```

   - **Released**: the normal state; the workflow bumps it by the picked step and commits the bump.
   - **No release**: an earlier run committed its bump and then failed, a draft was deleted, or someone bumped it by hand. The workflow releases that version as is and ignores the bump input. Tell the user and skip the bump question.
   - **Behind the latest tag** (`git tag -l 'v*' --sort=-v:refname | head -1`): the last release's bump commit never reached `main`. The workflow stops with `already exists`. Stop and tell the user.

   Then **suggest** a bump from `git log <last-tag>..origin/main --oneline`, by semantic versioning:
   - `major`: breaking changes (settings reset, dropped firmware, a different way to install).
   - `minor`: new features or visible improvements.
   - `patch`: bug fixes only.

   Ask the user with one `AskUserQuestion` call holding two questions:
   - **Bump**: one option per bump, each label showing the resulting version (`minor → 1.5.0`), the suggested one first and marked `(Recommended)`, with a one-line reason from the commit list. Leave it out when the version has no release (above).
   - **Release type**: `Normal (Recommended)` first (published: players get it through the update check and the Payload Manager catalog), then `Draft` (hidden until published by hand).

   The user's picks are the bump and the `draft` input, even when the bump differs from the suggestion. Done when the user has picked both and the resulting version passed the checks above.

4. **Write the release notes** to a file in the scratchpad. The app's update dialog on the PS5 shows these notes to players ([src/update/release_notes.cpp](../../../src/update/release_notes.cpp)), so write them for players, never as a commit list. Gather the changes with `git log <last-tag>..origin/main --oneline`, leaving out the translation commit from step 2 unless a new language arrived. Match the earlier releases (`gh release view v1.2.0`):
   - `## New features`, `## Improvements`, `## Bug fixes`, using only the sections that have entries.
   - `### <area>` groups under a section when it has several entries.
   - One bullet per change, saying what the player now sees or can do. UI names in **bold**, file names and IDs in `code`.

   Done when the user has approved the notes.

5. **Run the workflow** from `main`:

   ```sh
   gh workflow run release.yml --ref main -f bump=<patch|minor|major> -f draft=<true|false> -f notes="$(cat <notes-file>)"
   ```

   `draft=false` for Normal, `draft=true` for Draft. Then watch it: `gh run list --workflow release.yml -L 1`, then `gh run watch <run-id> --exit-status`. Done when all three jobs (Bump version, Build, Create release) are green. On failure, read `gh run view <run-id> --log-failed`, fix the cause on `main`, and run again.

6. **Check the release.** All three show the version and release type the user picked in step 3:
   - `gh release view vX.Y.Z --json isDraft,assets,body` lists `disk-space-analyzer-vX.Y.Z.elf`, the notes, and `isDraft` matching the pick.
   - `git fetch origin && git show origin/main:CMakeLists.txt | grep '^project('` shows `VERSION X.Y.Z`.
   - `node scripts/i18n.mjs check` still exits 0 on `origin/main`.

   Run `git pull` so the local `main` has the bump commit. Done when all three match.

## Draft mode

A run with `draft=true` creates a **draft**: only people with write access see it, it has no tag yet, and the app's update check and the Payload Manager catalog ignore it. The bump commit still lands on `main` for real, so the next run bumps past a draft. To redo a draft, delete it first (`gh release delete vX.Y.Z`); the next run then releases the same version again.

To publish a checked draft: `gh release edit vX.Y.Z --draft=false`. That creates the tag.

## After publishing

The Payload Manager catalog ([itsPLK/ps5-payloads-mirror](https://github.com/itsPLK/ps5-payloads-mirror)) picks up each published, stable release by itself. There is nothing to send there.
