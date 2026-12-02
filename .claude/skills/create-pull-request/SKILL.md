---
name: create-pull-request
description: Create a pull request for this project, with before/after screenshots in the body when the change touches the UI. Use when asked to open, create or update a PR.
---

# Create a pull request

A PR that changes what the player sees carries a **before/after preview**: screenshots of the same screen from `origin/main` and from the branch, side by side in the body. The reviewer judges a UI change from the preview, without running the branch.

## Steps

1. **Classify the change.** `git diff --name-only origin/main...` touching `web/` (layout, styles, text, icons, fonts), or `src/` code whose output the UI shows, is a **UI change**. Everything else (CI, build, scripts, skills, payload-only behaviour) skips steps 3 to 5. Done when the change is classified.

2. **Open the PR.** Push the branch and run `gh pr create --base main`. Write the body the way recent PRs do (`gh pr list --state merged -L 5 --json body`): a short summary of what the player now sees, then `## Changes` (per file), `## Before / after`, `## Testing`. Before/after with screenshots comes in step 5; meanwhile, a table of states (as in #29 or #32) fills that section. Done when `gh pr view` shows the PR and its number `<N>`.

3. **Take the screenshots** of `origin/main` (**before**) and the branch (**after**), with the steps in [Screenshots](#screenshots) below. Done when each pair shows the change: Read every PNG, and the before image shows the old look while the after image shows the new one. An identical pair means the steps never reached the changed screen; fix the steps and take them again.

4. **Upload** the PNGs to the `pr-assets` branch, one folder per PR. That branch holds only PR images, never merges, and keeps them out of `main`.

   ```sh
   git fetch origin pr-assets
   git worktree add --detach .context/pr-assets origin/pr-assets
   mkdir -p .context/pr-assets/pr-<N>
   cp .context/pr-shots/out/before/<name>.png .context/pr-assets/pr-<N>/before-<name>.png
   cp .context/pr-shots/out/after/<name>.png  .context/pr-assets/pr-<N>/after-<name>.png
   git -C .context/pr-assets add pr-<N>
   git -C .context/pr-assets commit -m "Screenshots for PR #<N>"
   git -C .context/pr-assets push origin HEAD:pr-assets
   git -C .context/pr-assets rev-parse HEAD   # <sha> for the links
   git worktree remove .context/pr-assets
   ```

   Done when `curl -sI https://raw.githubusercontent.com/igorwojda/ps5-disk-space-analyzer/<sha>/pr-<N>/after-<name>.png` answers `200`.

5. **Put the preview in the body** under `## Before / after`, linking images by the commit `<sha>` (a branch link changes as `pr-assets` grows):

   ```markdown
   | Before | After |
   |---|---|
   | <img src="https://raw.githubusercontent.com/igorwojda/ps5-disk-space-analyzer/<sha>/pr-<N>/before-<name>.png" width="480"> | <img src="…/after-<name>.png" width="480"> |
   ```

   - One row per screen. The pair that shows the change best goes first; further pairs go in a `<details><summary>…</summary>` block under it (PR #34 is the model).
   - A screen that is new in this PR has no before: write `—` in that cell.
   - A one-line caption above the table names the state shown (tab, focused row, dialog).

   Update the body with `gh pr edit <N> --body-file <file>`. Done when `gh pr view <N> --json body` has a table whose links all answer `200`.

6. **Clean up**: stop both servers (`pkill -f 'disk-space-analyzer --port 890[01]'`) and `git worktree remove --force .context/before`. Done when `git worktree list` shows no `.context` entry.

## Screenshots

The desktop build serves the same UI as the PS5 from `web/`, scanning a fake `/user` tree of sparse files ([scripts/fake-ps5.sh](../../../scripts/fake-ps5.sh)). [screenshot.mjs](screenshot.mjs) drives it in headless Chromium at the PS5's 1920×1080 with the keys a controller sends, so a before/after pair comes from one step list run against two servers.

1. **Build and make the fake tree.**

   ```sh
   make desktop
   [ -d build-desktop/fake-ps5/user ] || { scripts/fake-ps5.sh & sleep 3; pkill -f "$PWD/build-desktop/fake-ps5/user"; }
   ln -sfn "$PWD/build-desktop/fake-ps5" /tmp/fake-ps5-$(basename "$PWD")
   ```

   The app prints the scanned path in its header, and the PR is public: serve the tree from `/tmp/fake-ps5-<workspace>/user` so the screenshots carry no home folder. Link the parent folder, as above: a link straight to the tree (`/tmp/user`) hides the **Games** tab.

2. **Check out `origin/main`** for the before side: `git worktree add --detach .context/before origin/main`. When the diff touches `src/`, build it too (`make -C .context/before desktop`) and use `.context/before/build-desktop/disk-space-analyzer` as the before server; a `web/`-only change runs both sides on the branch's binary.

3. **Start both servers.**

   ```sh
   ./build-desktop/disk-space-analyzer --port 8900 --web .context/before/web "/tmp/fake-ps5-$(basename "$PWD")/user" > .context/before.log 2>&1 &
   ./build-desktop/disk-space-analyzer --port 8901 --web web "/tmp/fake-ps5-$(basename "$PWD")/user" > .context/after.log 2>&1 &
   ```

   A busy port moves the server to the next free one: read the real port from `listening on port` in each log.

4. **Install Playwright** once per workspace: `mkdir -p .context/pr-shots && (cd .context/pr-shots && npm init -y && npm i playwright)`. A missing browser is fixed by `npx playwright install chromium` in that folder.

5. **Shoot.** Plan the keys that reach the changed screen; the key map is `KEYS` in [web/app.js](../../../web/app.js) (`Enter` = Cross, `Escape` = Circle, `q`/`e` = L1/R1, `m` = menu, ` ` = Square). Start screen → `Enter` opens the `user` storage, whose scan needs `wait:6000`. Run the same steps against both ports:

   ```sh
   cd .context/pr-shots
   S=../../.claude/skills/create-pull-request/screenshot.mjs
   node $S http://localhost:8900/ out/before Enter wait:6000 e e shot:games
   node $S http://localhost:8901/ out/after  Enter wait:6000 e e shot:games
   ```

   A state no key reaches (a dialog fed by the network, an error) takes a `js:` step that calls the app's functions; `web/*.js` are plain scripts, so their top-level functions are globals. A change that only shows on some data (long names, empty lists, many files) needs that data in `scripts/fake-ps5.sh`: add it there in the same PR, so the next preview has it too, and rebuild the tree with `scripts/fake-ps5.sh --fresh` (stopped the same way as in step 1).
