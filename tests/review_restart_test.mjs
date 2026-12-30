// SPDX-License-Identifier: GPL-3.0-or-later
// A selection belongs to the scan it was made in. The scan count and the item ids start
// over when the app restarts, so the same numbers can then name another file: a delete or
// move of an old selection must be refused, after a restart and after a normal rescan, and
// the page must drop it.
//
//   (cd tests && npm ci) && node tests/review_restart_test.mjs build-desktop/disk-space-analyzer
import { createRequire } from 'node:module';
import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const { chromium } = createRequire(join(HERE, 'package.json'))('playwright');
const binary = process.argv[2];
if (!binary) { console.error('usage: node tests/review_restart_test.mjs <disk-space-analyzer binary>'); process.exit(2); }

let failed = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : ` -- ${JSON.stringify(detail)}`));
  failed += !ok;
};
const until = async (what, probe) => {
  for (const end = Date.now() + 20000; Date.now() < end;) {
    const v = await probe();
    if (v) return v;
    await new Promise((r) => setTimeout(r, 50));
  }
  throw new Error('timed out waiting for ' + what);
};

const spare = createServer();
const port = await new Promise((done) => spare.listen(0, '127.0.0.1', () => done(spare.address().port)));
await new Promise((done) => spare.close(done));
const url = `http://127.0.0.1:${port}`;
const tmp = realpathSync(mkdtempSync(join(tmpdir(), 'dsa-restart-')));

let app = null;
const get = async (path) => (await fetch(url + path)).json();
const post = async (path, params = {}) => {
  const r = await fetch(url + path, { method: 'POST', headers: { 'X-DSA': '1' }, body: new URLSearchParams(params) });
  return { status: r.status, ...await r.json() };
};
async function stop() {
  if (!app) return;
  const gone = new Promise((done) => app.once('exit', done));
  app.kill('SIGKILL');
  await gone;
  app = null;
}
async function launch(drive) {
  await stop();
  app = spawn(resolve(binary), ['--port', String(port), '--web', join(HERE, '..', 'web'), drive],
    { env: { ...process.env, DSA_CONSOLE_ROOT: tmp, HOME: tmp }, stdio: 'ignore' });
  await until('the app to start', () => get('/api/storages').catch(() => null));
}
// The scan's name ends in its count in this run, the whole of it before.
const count = (st) => String(st.scan).split('-').pop();
const ready = () => until('the app to be ready', async () => {
  const st = await get('/api/status');
  return st.phase === 'ready' && st;
});
async function scan(drive) {
  const r = await post('/api/scan', { path: drive });
  if (r.status !== 200) throw new Error('scan refused: ' + JSON.stringify(r));
  const st = await ready();
  return { st, items: (await get('/api/node')).children };
}

// A drive of its own for each case: the selected file, and a folder to move into.
let drives = 0;
function makeDrive() {
  const path = join(tmp, 'drive' + ++drives);
  const d = { path, picked: join(path, 'picked.bin'), other: join(path, 'other.bin'), dest: join(path, 'dest') };
  mkdirSync(d.dest, { recursive: true });
  writeFileSync(d.picked, Buffer.alloc(16384, 1));
  return d;
}
// Smaller than the picked file but bigger than the folder (4096 bytes on ext4), so in its
// place in the new list: takes over its id.
function swap(d) {
  rmSync(d.picked);
  writeFileSync(d.other, Buffer.alloc(8192, 2));
}
const change = { restart: launch, rescan: async () => {} };
const request = { delete: () => ({}), move: (d) => ({ dest: d.dest }) };

const channel = process.env.CHROME_CHANNEL ?? 'chrome';
let browser = null;
try {
  for (const [how, again] of Object.entries(change)) {
    for (const [op, extra] of Object.entries(request)) {
      const name = `${op} after a ${how}`;
      const d = makeDrive();
      await launch(d.path);
      const old = await scan(d.path);
      const id = old.items.find((x) => x.path === d.picked).id;
      await again(d.path);
      swap(d);
      const now = await scan(d.path);
      const otherId = now.items.find((x) => x.path === d.other).id;
      if (how === 'restart') {
        check(`${name}: the scan count and the id repeat`, count(now.st) === count(old.st) && otherId === id,
          { scans: [count(old.st), count(now.st)], ids: [id, otherId] });
      }
      check(`${name}: the scan has a new URL-safe name`, /^[\w.-]+$/.test(now.st.scan) && old.st.scan !== now.st.scan,
        [old.st.scan, now.st.scan]);
      // otherId: the dangerous case for a rescan too, whose ids do not repeat.
      for (const [what, params] of [
        ['the old scan', { scan: old.st.scan }],
        ['only the scan count, as older pages sent it', { scan: count(now.st) }],
        ['no scan at all', {}],
      ]) {
        const r = await post('/api/' + op, { ids: otherId, ...params, ...extra(d) });
        await ready();
        check(`${name}: refused with ${what}`, r.status === 409 && r.stale === true && existsSync(d.other), r);
      }
      const r = await post('/api/' + op, { ids: otherId, scan: now.st.scan, ...extra(d) });
      await ready();
      check(`${name}: works with the current scan`, r.status === 200 && !existsSync(d.other) &&
        existsSync(join(d.dest, 'other.bin')) === (op === 'move'), r);
    }
  }

  // The page: a selection made before the change, the new scan done by another device.
  browser = await chromium.launch(channel ? { channel } : {});
  for (const [how, again] of Object.entries(change)) {
    for (const confirm of [true, false]) {
      const d = makeDrive();
      await launch(d.path);
      await scan(d.path);
      const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
      await page.goto(url);
      await page.waitForFunction(() => S.screen === 'browse' && S.node && !restorePlace);
      // The page's own check is held back, so the change happens before it looks.
      await page.waitForFunction(() => { if (scanWatching) return false; scanWatching = true; return true; });
      await page.evaluate(() => { addMark(S.node.children.find((x) => x.name === 'picked.bin')); openReview(); });
      await again(d.path);
      swap(d);
      // The page scanned once more when it opened: as many scans, so the counts match.
      if (how === 'restart') await scan(d.path);
      const { st } = await scan(d.path);
      if (confirm) await page.evaluate(() => { askDelete(); S.dialog.onChoose(1); });
      else await page.evaluate(() => { askDelete(); scanWatching = false; });
      const name = `page, ${confirm ? 'delete confirmed' : 'left open'} after a ${how}`;
      const cleared = await page.waitForFunction((t) => S.scanId === t && S.screen === 'browse' && !S.marked.size && !S.dialog &&
        S.node && S.node.children.some((x) => x.name === 'other.bin'), st.scan, { timeout: 10000 }).then(() => true, () => false);
      check(`${name}: the selection is dropped and the new scan shown`, cleared,
        await page.evaluate(() => [S.screen, S.marked.size, S.scanId]));
      check(`${name}: nothing is deleted`, existsSync(d.other) && (await ready()).result.seq === 0, d.other);
      if (confirm && how === 'restart') {
        await page.evaluate(() => { addMark(S.node.children.find((x) => x.name === 'other.bin')); askDelete(); S.dialog.onChoose(1); });
        await until('the new selection to be deleted', () => !existsSync(d.other));
        check('page: a new selection is deleted', true);
      }
      await page.close();
    }
  }
} finally {
  if (browser) await browser.close();
  await stop();
  rmSync(tmp, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
