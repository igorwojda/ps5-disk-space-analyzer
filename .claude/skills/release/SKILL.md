---
name: release
description: Release a new version of the app through the Release GitHub Actions workflow. Use when asked to release, publish or cut a version, bump the version, or write release notes.
---

# Release

A release is one run of the **Release** workflow ([.github/workflows/release.yml](../../../.github/workflows/release.yml)). The workflow is the only release path: it bumps the version in `CMakeLists.txt`, commits it to `main`, builds the ELF on CI and creates the GitHub release with `disk-space-analyzer-vX.Y.Z.elf` attached. Version commits, tags, ELF uploads and `gh release create` all belong to the workflow; a hand-made release skips the CI build and drifts from the version in `CMakeLists.txt`.

## Steps

1. **Check `main` is ready.** Everything to release is pushed to `origin/main`, and the latest **Build** run on `main` is green: `gh run list --workflow build.yml --branch main -L 1`. Done when the run shows `success`.

2. **Pick the bump.** The workflow bumps from the latest `vX.Y.Z` tag (`git tag -l 'v*' --sort=-v:refname | head -1`), not from `CMakeLists.txt`.
   - `patch`: bug fixes only.
   - `minor`: new features or visible improvements.
   - `major`: breaking changes (settings reset, dropped firmware, a different way to install).

   If `CMakeLists.txt` is already ahead of the tag (someone bumped it by hand), pick the bump that lands on that version; the workflow then makes no commit. Done when the user has confirmed the bump and the resulting version.

3. **Write the release notes** to a file in the scratchpad. The app's update dialog on the PS5 shows these notes to players ([src/update/release_notes.cpp](../../../src/update/release_notes.cpp)), so write them for players, never as a commit list. Gather the changes with `git log <last-tag>..origin/main --oneline`. Match the earlier releases (`gh release view v1.2.0`):
   - `## New features`, `## Improvements`, `## Bug fixes`, using only the sections that have entries.
   - `### <area>` groups under a section when it has several entries.
   - One bullet per change, saying what the player now sees or can do. UI names in **bold**, file names and IDs in `code`.

   Done when the user has approved the notes.

4. **Run the workflow** from `main`:

   ```sh
   gh workflow run release.yml --ref main -f bump=<patch|minor|major> -f notes="$(cat <notes-file>)"
   ```

   Then watch it: `gh run list --workflow release.yml -L 1`, then `gh run watch <run-id> --exit-status`. Done when all three jobs (Bump version, Build, Create release) are green. On failure, read `gh run view <run-id> --log-failed`, fix the cause on `main`, and run again.

5. **Check the release.** `gh release view vX.Y.Z` lists `disk-space-analyzer-vX.Y.Z.elf` and the notes. Run `git pull` so the local `main` has the bump commit.

## Draft mode

While the workflow is being tested, `env.DRAFT` in `release.yml` is `true` and every run creates a **draft**: only people with write access see it, it has no tag yet, and the app's update check and the Payload Manager catalog ignore it. The bump commit still lands on `main` for real.

To publish a checked draft: `gh release edit vX.Y.Z --draft=false`. That creates the tag. Once drafts have proven reliable, set `DRAFT: false` so runs publish directly.

## After publishing

The Payload Manager catalog ([itsPLK/ps5-payloads-mirror](https://github.com/itsPLK/ps5-payloads-mirror)) picks up each published, stable release by itself. There is nothing to send there.
