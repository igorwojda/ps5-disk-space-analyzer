---
name: release
description: This project's release facts (workflow, version file, artifact, translations check, who reads the notes). Use together with iw:create-release when asked to release, publish or cut a version, bump the version, or write release notes.
---

# Release

Follow **iw:create-release**. This project's specifics:

- **Workflow**: [.github/workflows/release.yml](../../../.github/workflows/release.yml), inputs `bump`, `draft`, `notes`. Jobs: Bump version, Build, Create release.
- **Version file**: `CMakeLists.txt`, line `project(disk-space-analyzer VERSION X.Y.Z)`. A version without a release is released as is; the `bump` input is ignored. A version behind the latest tag stops the workflow with `already exists`.
- **Artifact**: `disk-space-analyzer-vX.Y.Z.elf`.
- **CI on `main`**: the **Build** workflow (`gh run list --workflow build.yml --branch main -L 1`). PRs merge only after the **Build PS5 payload** check passes: `gh pr checks --watch`, then `gh pr merge --squash --delete-branch`.
- **Translations gate**: `node scripts/i18n.mjs check` (exit 0 = complete), `node scripts/i18n.mjs prune` to drop unused texts, `node scripts/i18n.mjs keys` for where each text is used. Text rules are at the top of [web/i18n.js](../../../web/i18n.js): button names (Cross, Circle, Square, Triangle) stay unchanged, plural entries are objects keyed by plural category.
- **Translated names**: write names (settings, options, buttons, menu entries, hints-bar actions, tabs, headings) the way the PS5 system software does in that language: title case where its UI uses it, its own convention otherwise (German capitalizes nouns only; French, Spanish and Polish keep sentence case), one style per language.
- **Breaking changes** (`major`): settings reset, dropped firmware, a different way to install.
- **Release notes**: the app's update dialog on the PS5 shows them to players ([src/update/release_notes.cpp](../../../src/update/release_notes.cpp)), so write for players. Earlier example: `gh release view v1.2.0`.
- **Draft**: the app's update check and the Payload Manager catalog ignore drafts.
- **After publishing**: the Payload Manager catalog ([itsPLK/ps5-payloads-mirror](https://github.com/itsPLK/ps5-payloads-mirror)) picks up each published, stable release by itself. There is nothing to send there.
