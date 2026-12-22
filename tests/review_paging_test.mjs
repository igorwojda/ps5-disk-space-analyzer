// SPDX-License-Identifier: GPL-3.0-or-later
// A folder with more items than one /api/node reply lists (25,000 of them): every
// item can be reached, page by page, in an order that holds across the pages, and
// Select Page takes the page on screen only and says so.
//
//   (cd tests && npm ci) && node tests/review_paging_test.mjs build-desktop/disk-space-analyzer
import { createRequire } from 'node:module';
import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const { chromium } = createRequire(join(HERE, 'package.json'))('playwright');
const binary = process.argv[2];
if (!binary) { console.error('usage: node tests/review_paging_test.mjs <disk-space-analyzer binary>'); process.exit(2); }

let failed = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : ` -- ${JSON.stringify(detail)}`));
  failed += !ok;
};

const spare = createServer();
const port = await new Promise((done) => spare.listen(0, '127.0.0.1', () => done(spare.address().port)));
await new Promise((done) => spare.close(done));

// big/: item-1 ... item-24999 and the folder item-25000; the higher the number,
// the older. A few have a size, the rest are empty. exact/: just one full page.
const N = 25000, PAGE = 5000, DAY = 86400, NOW = Math.floor(Date.now() / 1000);
const root = mkdtempSync(join(tmpdir(), 'dsa-paging-'));
const big = join(root, 'big'), exact = join(root, 'exact');
mkdirSync(join(big, 'item-25000', 'deep'), { recursive: true });
mkdirSync(exact);
const old = (i) => NOW - DAY - i * 60;
for (let i = 1; i < N; i++) {
  const p = join(big, `item-${i}`);
  writeFileSync(p, i % 6000 === 0 ? Buffer.alloc(i * 10) : '');
  utimesSync(p, old(i), old(i));
}
for (const d of ['item-25000/deep', 'item-25000']) utimesSync(join(big, d), old(N), old(N));
for (let i = 1; i <= PAGE; i++) writeFileSync(join(exact, `e${i}`), '');

const app = spawn(resolve(binary), ['--port', String(port), '--web', join(HERE, '..', 'web'), root],
  { env: { ...process.env, DSA_CONSOLE_ROOT: root, HOME: root }, stdio: 'ignore' });
const url = `http://127.0.0.1:${port}`;
const get = async (path) => (await fetch(url + path)).json();
const channel = process.env.CHROME_CHANNEL ?? 'chrome';
let browser;
try {
  browser = await chromium.launch(channel ? { channel } : {});
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
  page.setDefaultTimeout(15000);
  const errors = [];
  page.on('pageerror', (e) => errors.push(e.message));
  for (let i = 0; ; i++) {
    try { await page.goto(url); break; } catch (e) { if (i > 50) throw e; await page.waitForTimeout(100); }
  }
  await page.waitForFunction(() => S.screen === 'home' && S.storages.length > 0);
  await page.evaluate((path) => startScan(S.storages.find((s) => s.path === path)), root);
  await page.waitForFunction(() => S.screen === 'browse' && S.node);

  // ---- the server
  const top = await get('/api/node');
  const id = top.children.find((c) => c.name === 'big').id;
  const num = (c) => Number(c.name.slice(5));
  const all = async (sort) => {
    const pages = [];
    for (let at = 0; at < N; at += PAGE) pages.push(await get(`/api/node?id=${id}&sort=${sort}&at=${at}`));
    return pages;
  };
  const up = Array.from({ length: N }, (_, i) => i + 1), down = [...up].reverse();
  const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
  const orders = Object.fromEntries(await Promise.all(['name', 'name-desc', 'date', 'date-desc', 'size', 'size-asc']
    .map(async (s) => [s, await all(s)])));
  const rows = (s) => orders[s].flatMap((p) => p.children);
  for (const [sort, want] of [['name', up], ['name-desc', down], ['date', down], ['date-desc', up]])
    check(`${sort}: the pages together are the whole folder in order`, same(rows(sort).map(num), want), rows(sort).slice(0, 5).map(num));
  for (const [sort, sign] of [['size', -1], ['size-asc', 1]]) {
    const r = rows(sort);
    check(`${sort}: in order across the pages, each item once`, new Set(r.map((c) => c.id)).size === N &&
      r.every((c, i) => !i || sign * (c.size - r[i - 1].size) > 0 || (c.size === r[i - 1].size && num(c) > num(r[i - 1]))), r.slice(0, 6).map(num));
  }
  check('each page says where it is', orders.name.every((p, i) => p.offset === i * PAGE && p.total === N && p.more === N - (i + 1) * PAGE),
    orders.name.map((p) => [p.offset, p.total, p.more]));
  const past = await get(`/api/node?id=${id}&sort=name&at=99999999`);
  check('a row past the end gives the last page', past.offset === N - PAGE && past.more === 0, past.offset);
  const named = await get(`/api/node?id=${id}&sort=name&name=item-12345`);
  check('an item is found by name on its page', named.offset === 10000 && named.children.some((c) => c.name === 'item-12345'), named.offset);
  const leaf = await get(`/api/node?id=${orders.name[0].children[0].id}`);
  check('no children: an empty page', leaf.total === 0 && leaf.offset === 0 && leaf.children.length === 0, leaf);

  // ---- the page
  const at = () => page.evaluate(() => ({ offset: S.node.offset, focus: (S.node.children[S.focus] || {}).name, sort: S.node.sort,
    meta: document.querySelector('.ptrow .meta').textContent, bar: [...document.querySelectorAll('.menubar .mbtn')].filter((b) => b.title || b.querySelector('.mlab').offsetWidth)
      .map((b) => b.title || b.textContent.trim()).join(' | '),
    marked: S.marked.size, toast: document.querySelector('#toast').textContent, rows: document.querySelectorAll('.row').length }));
  const until = (offset, sort) => page.waitForFunction(([o, s]) => S.node.offset === o && S.node.sort === s && !S.node.turning, [offset, sort]);
  const sortBy = async (key) => {
    await page.evaluate(() => chooseSort());
    await page.evaluate((k) => closeDialog(Object.keys(SORTS).indexOf(k)), key);
    await page.waitForFunction((k) => S.node.sort === k, key);
  };
  await page.evaluate((i) => openNode(i), id);
  await page.waitForFunction((i) => S.node.id === i, id);
  await sortBy('name');
  await page.evaluate(() => openNode(S.node.id));
  await page.waitForFunction(() => S.focus === 0 && S.node.children[0].name === 'item-1');
  let v = await at();
  check('the title shows which items are listed', v.meta.includes('1–5,000 of 25,000 items'), v.meta);
  check('the menu bar offers the page, not all', v.bar.includes('Select Page') && !v.bar.includes('Select All') && v.bar.includes('Next Page'), v.bar);
  check('only the rows near the screen are drawn', v.rows < 100, v.rows);
  // At every interface size the label with the scope shows, and the bar fits.
  const sizes = await page.evaluate(() => SETTINGS.find((d) => d.key === 'textSize').values.filter((size) => {
    settings.textSize = size; applySettings(); render();
    const label = [...document.querySelectorAll('.menubar .mlab')].find((x) => x.textContent === 'Select Page');
    return !label.offsetWidth || document.querySelector('.menubar').getBoundingClientRect().right > document.querySelector('.chartsw').getBoundingClientRect().left;
  }));
  check('Select Page is readable at every interface size', sizes.length === 0, sizes);
  await page.evaluate(() => { settings.textSize = 1; applySettings(); render(); });
  if (process.env.SHOT) await page.screenshot({ path: process.env.SHOT });

  await page.evaluate(() => selectAll());
  v = await at();
  check('Select Page takes this page and says so', v.marked === PAGE && v.toast.includes('5,000 items selected on this page only: the folder has 25,000') &&
    v.bar.includes('Unselect Page'), v);

  // Down from the last row, then back up with L2.
  await page.evaluate(() => { S.focus = S.node.children.length - 1; render(); });
  await page.keyboard.press('ArrowDown');
  await until(PAGE, 'name');
  v = await at();
  check('Down from the last row goes on to the next page', v.focus === 'item-5001' && v.meta.includes('5,001–10,000 of 25,000'), v);
  check('the next page is not selected, the first stays so', v.marked === PAGE && v.bar.includes('Select Page') && !v.bar.includes('Unselect Page'), v);
  await page.evaluate(() => selectAll());
  check('selecting a second page adds to the first', (await at()).marked === 2 * PAGE, await at());
  await page.evaluate(() => selectAll());
  v = await at();
  check('Unselect Page leaves the other page selected', v.marked === PAGE && v.toast.includes('Selection cleared on this page'), v);
  await page.keyboard.press('PageUp');
  await until(0, 'name');
  check('Page Up from the first row goes back a page', num({ name: (await at()).focus }) > PAGE - 20, await at());

  // The menu bar's page buttons, up to the last page and no further.
  const press = (label) => page.locator(`.mbtn[title="${label}"]`).click();
  for (let o = PAGE; o < N; o += PAGE) { await press('Next Page'); await until(o, 'name'); }
  await press('Next Page');
  v = await at();
  check('Next Page reaches the last page and stops there', v.offset === N - PAGE && v.toast.includes('This is the last page') &&
    v.meta.includes('20,001–25,000 of 25,000'), v);

  // Into the folder on the last page and back out to it.
  await page.evaluate(() => { S.mfocus = -1; S.focus = S.node.children.length - 1; render(); });
  await page.keyboard.press('Enter');
  await page.waitForFunction(() => S.node.name === 'item-25000');
  await page.keyboard.press('ArrowLeft');
  await page.waitForFunction(() => S.node.name === 'big');
  v = await at();
  check('leaving a folder comes back to its page', v.offset === N - PAGE && v.focus === 'item-25000', v);

  // The order is the whole folder's: the last by name is the oldest, on page one.
  await sortBy('date');
  v = await at();
  check('a new order keeps the item in focus, on the page it is on now', v.offset === 0 && v.focus === 'item-25000', v);
  await sortBy('name');
  v = await at();
  check('and back', v.offset === N - PAGE && v.focus === 'item-25000', v);

  // A place deep in a later page is found again by its path.
  await page.evaluate((p) => openPath(p, 'deep'), join(big, 'item-25000'));
  await page.waitForFunction(() => S.node.name === 'item-25000');
  check('a folder on a later page opens by its path', (await at()).focus === 'deep', await at());

  // A delete on a later page comes back to it.
  await page.evaluate(([i]) => { S.marked.clear(); return openNode(i, null, { name: 'item-12345' }); }, [id]);
  await page.waitForFunction(() => S.node.offset === 10000);
  await page.evaluate(() => { toggleMark(focusedItem()); return runDelete(markedList(), S.scanId); });
  await page.waitForFunction(() => S.screen === 'browse' && S.node && S.node.total === 24999);
  v = await at();
  check('after a delete the list is at the next item, on the same page', v.offset === 10000 && v.focus === 'item-12346', v);
  check('only the selected item was deleted', !existsSync(join(big, 'item-12345')) && existsSync(join(big, 'item-12344')), 'wrong file gone');

  // The Games tab's folders are listed the same way.
  await page.evaluate((i) => {
    dialogs.dismiss();
    clearTimeout(gamesTimer);
    S.tab = S.gkind = 2;
    S.game = { gid: 'x', name: 'Game', parts: [], size: 1, files: 1 };
    S.gpart = { id: i, path: S.node.path, name: 'Game (PS5)' };
    return openGameNode(i);
  }, id);
  await page.evaluate(() => { S.nfocus = S.gnode.children.length - 1; render(); });
  await page.keyboard.press('ArrowDown');
  await page.waitForFunction(() => S.gnode.offset === 5000);
  check('a game folder has pages too', await page.evaluate(() => S.nfocus === 0 && S.gnode.children[0].name === 'item-5001'), 'wrong row');

  // One full page is a whole folder: nothing about pages.
  await page.evaluate((i) => { S.tab = 0; S.game = S.gpart = S.gnode = null; return openNode(i); }, top.children.find((c) => c.name === 'exact').id);
  v = await at();
  check('a folder that fits has Select All and no pages', v.bar.includes('Select All') && !v.bar.includes('Next Page') && v.meta.includes('5,000 files'), v);
  await page.evaluate(() => selectAll());
  v = await at();
  check('and Select All takes all of it', v.marked === PAGE && v.toast.includes('5,000 items selected') && !v.toast.includes('page'), v);
  check('no errors in the page', errors.length === 0, errors);
} finally {
  if (browser) await browser.close();
  app.kill();
  rmSync(root, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
