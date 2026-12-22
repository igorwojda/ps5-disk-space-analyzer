// SPDX-License-Identifier: GPL-3.0-or-later
// Opening an item from another list or the chart shows it in its folder: the Folders
// tab opens on the parent, with the item focused. Real keys and clicks in Chrome,
// against the desktop build, on a small drive made for the test.
//
//   (cd tests && npm ci) && node tests/review_reveal_test.mjs build-desktop/disk-space-analyzer [web folder]
import { createRequire } from 'node:module';
import { spawn } from 'node:child_process';
import { mkdirSync, mkdtempSync, realpathSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const { chromium } = createRequire(join(HERE, 'package.json'))('playwright');
const binary = process.argv[2];
if (!binary) { console.error('usage: node tests/review_reveal_test.mjs <disk-space-analyzer binary> [web folder]'); process.exit(2); }
const web = resolve(process.argv[3] || join(HERE, '..', 'web'));

let failed = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : ` -- ${detail}`));
  failed += !ok;
};

const spare = createServer();
const port = await new Promise((done) => spare.listen(0, '127.0.0.1', () => done(spare.address().port)));
await new Promise((done) => spare.close(done));

// Neither target is the first row of its folder, so focus left at the top fails.
const root = realpathSync(mkdtempSync(join(tmpdir(), 'dsa-reveal-')));
const drive = join(root, 'user');
const old = Date.now() / 1000 - 30 * 86400;  // past the age Clean Up waits for
const file = (rel, mib) => {
  const p = join(drive, rel);
  mkdirSync(dirname(p), { recursive: true });
  writeFileSync(p, Buffer.alloc(mib * 1024 * 1024));
  utimesSync(p, old, old);
  return p;
};
file('data/logs/bigger.bin', 20);
const log = file('data/logs/app.log', 12);  // in Biggest Files and in Clean Up
const nested = file('data/nested.bin', 8);  // near enough to the top for the Folders chart to draw it

const app = spawn(resolve(binary), ['--port', String(port), '--web', web, drive],
  { env: { ...process.env, DSA_CONSOLE_ROOT: root, HOME: root }, stdio: 'ignore' });
const url = `http://127.0.0.1:${port}/`;
const channel = process.env.CHROME_CHANNEL ?? 'chrome';  // as in web_test.mjs
let browser;
try {
  browser = await chromium.launch(channel ? { channel } : {});
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
  page.setDefaultTimeout(10000);
  for (let i = 0; ; i++) {
    try { await page.goto(url); break; } catch (e) { if (i > 50) throw e; await page.waitForTimeout(100); }
  }
  const id = (testid) => page.locator(`#main [data-testid="${testid}"]:not(.ghost)`).first();
  const place = () => page.evaluate(() => {
    const at = (sel) => { const e = document.querySelector(sel); return e ? e.dataset.testid : null; };
    return { screen: document.documentElement.dataset.screen, tab: at('#main .tab.on'), row: at('#main .row.focus:not(.ghost)') };
  });
  const until = (want) => page.waitForFunction(([tab, row]) => {
    const on = document.querySelector('#main .tab.on'), f = document.querySelector('#main .row.focus:not(.ghost)');
    return document.documentElement.dataset.screen === 'browse' && on && on.dataset.testid === tab
      && (!row || (f && f.dataset.testid === row));
  }, want, { timeout: 5000 }).then(() => true, () => false);

  // Every case starts at the drive's top folder, so the item's folder must be opened.
  const start = async (tab) => {
    if (await page.evaluate(() => document.documentElement.dataset.screen) === 'review') await page.keyboard.press('Escape');
    await id('tab:0').click();
    if (await page.locator('#main [data-act="crumb"]').count()) await page.locator('#main [data-act="crumb"]').first().click();
    if (!await until(['tab:0', 'row:' + join(drive, 'data')])) throw new Error(`not at the top folder: ${JSON.stringify(await place())}`);
    if (tab) { await id('tab:' + tab).click(); await id('row:' + log).waitFor(); }
  };
  const focusLog = async () => {
    await page.keyboard.press('PageUp');
    for (let i = 0; i < 10 && (await place()).row !== 'row:' + log; i++) await page.keyboard.press('ArrowDown');
    if ((await place()).row !== 'row:' + log) throw new Error(`cannot focus app.log: ${JSON.stringify(await place())}`);
  };
  const shows = async (name, path = log) => check(name, await until(['tab:0', 'row:' + path]), JSON.stringify(await place()));

  await page.locator('#main [data-act="storage"]').first().click();
  await id('tab:0').waitFor();
  const idOf = (path) => page.evaluate(async (p) => (await (await fetch('/api/biggest')).json()).find((x) => x.path === p).id, path);

  await start(1); await focusLog(); await page.keyboard.press('Enter');
  await shows('Cross in Biggest Files opens the folder on the file');
  await start(1); await focusLog(); await page.keyboard.press('ArrowRight');
  await shows('Right in Biggest Files does too');
  await start(1); await id('row:' + log).click();
  await shows('a click in Biggest Files does too');
  await start(1); await id('seg:' + await idOf(log)).click();
  await shows('a click on the Biggest Files chart does too');
  await start(4); await focusLog(); await page.keyboard.press('Enter');
  await shows('Cross in Clean Up does too');
  await start(4); await id('row:' + log).click();
  await shows('a click in Clean Up does too');
  await start(); await id('seg:' + await idOf(nested)).click();
  await shows('a click on a file inside the Folders chart does too', nested);

  await start(1); await focusLog(); await page.keyboard.press('Space');  // select it
  const review = async () => {
    await start();
    await page.keyboard.press('Tab');
    await page.waitForFunction(() => document.documentElement.dataset.screen === 'review');
  };
  await review(); await page.keyboard.press('Enter');
  await shows('Cross in Review does too');
  await review(); await page.locator('#main [data-act="row"]').first().click();
  await shows('a click in Review does too');
  check('the first screen is shown', await page.evaluate(() => document.documentElement.dataset.ready === '1'), 'the stage is hidden');
} finally {
  if (browser) await browser.close();
  app.kill();
  rmSync(root, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
