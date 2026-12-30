// SPDX-License-Identifier: GPL-3.0-or-later
// The web UI in a real browser (Chrome, through Playwright) against the desktop build:
// the page can leave for another origin (PS5-139), and the status bar shows when a
// development build was made (PS5-162), and Support's QR code and link both lead to the
// support page, by controller too (PS5-63).
//
//   (cd tests && npm ci) && node tests/web_test.mjs build-desktop/disk-space-analyzer
import { createRequire } from 'node:module';
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const { chromium } = createRequire(join(HERE, 'package.json'))('playwright');
const binary = process.argv[2];
if (!binary) { console.error('usage: node tests/web_test.mjs <disk-space-analyzer binary>'); process.exit(2); }

let failed = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : ` -- ${detail}`));
  failed += !ok;
};

// A server on a port of its own: another origin, like another payload's page.
const listen = (server) => new Promise((done) => server.listen(0, '127.0.0.1', () => done(server.address().port)));
const other = createServer((req, res) => { res.setHeader('Content-Type', 'text/html'); res.end('<title>Other</title>other'); });
const otherUrl = `http://127.0.0.1:${await listen(other)}/`;
const spare = createServer();
const appPort = await listen(spare);  // a free port for the app
await new Promise((done) => spare.close(done));

const root = mkdtempSync(join(tmpdir(), 'dsa-web-'));
const app = spawn(resolve(binary), ['--port', String(appPort), '--web', join(HERE, '..', 'web'), root],
  { env: { ...process.env, DSA_CONSOLE_ROOT: root, HOME: root }, stdio: 'ignore' });
const appUrl = `http://127.0.0.1:${appPort}/`;

// The PS5 has no channel to pick: Chrome is on the CI runners and most desks,
// so no browser download. CHROME_CHANNEL= (empty) uses Playwright's own Chromium.
const channel = process.env.CHROME_CHANNEL ?? 'chrome';
const browser = await chromium.launch(channel ? { channel } : {});
try {
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
  const open = async () => {
    for (let i = 0; ; i++) {
      try { await page.goto(appUrl); break; } catch (e) { if (i > 50) throw e; await page.waitForTimeout(100); }
    }
    await page.waitForFunction(() => document.querySelector('#main').children.length > 0);
  };
  const leaves = async (name, code) => {
    await open();
    await page.evaluate(code, otherUrl);
    const left = await page.waitForURL(otherUrl, { timeout: 5000 }).then(() => true, () => false);
    check(name, left, `still on ${page.url()}`);
  };

  // A development build: the version, then when it was built.
  await open();
  await page.waitForFunction(() => document.querySelector('#statusbar').textContent.includes('Built'));
  const bar = await page.textContent('#statusbar span');
  check('the status bar shows the version and when a development build was made',
    new RegExp(`^v\\d+\\.\\d+\\.\\d+-${process.env.CI ? 'dev' : 'local'}\\+[0-9a-f]{7} · Built \\S`).test(bar), bar);

  // A report may count games before scanning any drives, or after reusing one.
  const subtitles = await page.evaluate(() => {
    const previous = S.scan;
    const labels = [0, 1, 2].map((index) => {
      S.scan = { state: 'games', index, total: 2 };
      const box = document.createElement('div');
      box.innerHTML = renderProgress('report')[0];
      return box.querySelector('.mid-label')?.textContent || '';
    });
    S.scan = previous;
    return labels;
  });
  check('a report says almost done only after all drives have been scanned',
    !subtitles[0] && !subtitles[1] && subtitles[2] === 'Almost done: then the report is ready', JSON.stringify(subtitles));

  // The dialog and its bottom hint both offer the same hold action.
  const target = join(root, 'delete-me.bin');
  writeFileSync(target, Buffer.alloc(1024 * 1024));
  await page.locator('#main [data-act="storage"]').first().click();
  await page.locator('#main .row.focus[data-testid$="/delete-me.bin"]').waitFor({ timeout: 5000 });
  await page.keyboard.press('Space');
  await page.keyboard.press('Tab');
  await page.locator('#main .delbtn').click();
  const confirm = page.locator('#hints [data-a="confirm"]');
  await confirm.click();
  check('a tap on Hold to Confirm leaves the file alone', existsSync(target) && await page.locator('#dialog .fill').count() === 1, 'dialog closed or file gone');
  await page.mouse.down();
  await page.waitForFunction(() => parseFloat(document.querySelector('#dialog .fill')?.style.width) > 0, null, { timeout: 3000 });
  await page.mouse.up();
  await page.keyboard.press('Escape');
  check('cancelling a partial hold keeps the file', existsSync(target), 'file gone');
  await page.locator('#main .delbtn').click();
  await confirm.hover();
  await page.mouse.down();
  const deleted = await page.waitForResponse(r => r.url().endsWith('/api/delete'), { timeout: 3500 }).catch(() => null);
  await page.mouse.up();
  await page.waitForFunction(() => document.documentElement.dataset.screen !== 'deleting');
  check('holding the confirmation hint deletes the selected file', deleted?.ok() && !existsSync(target), 'file still present or request failed');
  await page.evaluate(() => fetch('/api/forget', { method: 'POST' }).then(r => r.text()));

  await leaves('location.href opens another origin', (url) => { location.href = url; });
  await leaves('a script click on a link opens another origin', (url) => {
    const a = document.createElement('a');
    a.href = url;
    document.body.appendChild(a);
    a.click();
  });

  // The guard stays: Cross pressed with the pointer unused clicks wherever the
  // pointer rests, and a link that happens to be there must not open.
  await open();
  await page.evaluate((url) => {
    const a = document.createElement('a');
    a.href = url;
    a.textContent = 'link';
    a.style.cssText = 'position:fixed;left:0;top:0;width:50px;height:50px;z-index:99999';
    document.body.appendChild(a);
  }, otherUrl);
  await page.mouse.down();  // at (0,0), with no move first: a Cross press
  await page.mouse.up();
  await page.waitForTimeout(1000);
  check('a Cross press that lands on a link does not open it', page.url() === appUrl, `went to ${page.url()}`);

  // Support: the QR code as drawn, read back, during its motion and after it.
  await page.evaluate(() => forgetScan());
  const SUPPORT_URL = 'https://igorwojda.com/donate/da/';
  await page.context().route(SUPPORT_URL, (r) => r.fulfill({ contentType: 'text/html', body: 'support' }));
  await open();
  await page.addScriptTag({ path: createRequire(join(HERE, 'package.json')).resolve('jsqr') });
  const readQr = async () => {
    // By place, not by element: a redraw of the dialog replaces the element.
    const clip = await page.evaluate(() => {
      const r = document.querySelector('.sqr svg').getBoundingClientRect();
      return { x: r.x, y: r.y, width: r.width, height: r.height };
    });
    const png = (await page.screenshot({ clip })).toString('base64');
    return page.evaluate(async (src) => {
      const img = new Image();
      img.src = 'data:image/png;base64,' + src;
      await img.decode();
      const c = document.createElement('canvas');
      c.width = img.width; c.height = img.height;
      const g = c.getContext('2d');
      g.drawImage(img, 0, 0);
      const code = jsQR(g.getImageData(0, 0, c.width, c.height).data, c.width, c.height);
      return code && code.data;
    }, png);
  };
  const playing = () => page.evaluate(() => document.querySelector('.sqr').classList.contains('play'));
  const focused = () => page.evaluate(() => S.dialog && S.dialog.buttons[S.dialog.focus]);
  await page.evaluate(() => openAbout());
  check('About opens on Close without a QR code', await focused() === 'Close' && !await page.locator('.sqr, .support-link').count(), await focused());
  await page.keyboard.press('Escape');
  const heart = page.locator('.home-btn .heart');
  const beat = await heart.evaluate((el) => {
    const animation = el.getAnimations()[0];
    if (!animation) return null;
    return [animation.effect.getTiming().duration, ...animation.effect.getKeyframes().map(k => k.transform)];
  });
  check('the second heartbeat is stronger and the cycle takes four seconds',
    beat && beat[0] === 4000 && beat[2] === 'scale(1.16)' && beat[4] === 'scale(1.29)', JSON.stringify(beat));
  // Measure the resting icon, independent of the current phase of its transform.
  await page.emulateMedia({ reducedMotion: 'reduce' });
  const centered = await page.locator('.home-btn').evaluateAll(buttons => buttons.every(button => {
    const box = button.getBoundingClientRect();
    const [icon, label] = Array.from(button.children, el => el.getBoundingClientRect());
    return Math.abs(icon.left + label.right - box.left - box.right) < 1 &&
      Math.abs(icon.top + icon.bottom - label.top - label.bottom) < 1;
  }));
  await page.emulateMedia({ reducedMotion: 'no-preference' });
  check('home button icons and labels are centered together', centered, 'uneven spacing');
  await page.keyboard.press('ArrowUp');
  await page.keyboard.press('Enter');
  check('the QR code plays when Support opens', await playing(), 'no motion class');
  let read = await readQr();
  check('the QR code leads to the support page while it plays', read === SUPPORT_URL, read);
  // A redraw goes on from where the motion got to.
  await page.evaluate(() => render());
  const at = await page.evaluate(() => parseFloat(getComputedStyle(document.querySelector('.sqr')).getPropertyValue('--t0')));
  check('a redraw does not start the motion again', at < 0 || !await playing(), `--t0 is ${at}`);
  await page.waitForFunction(() => !document.querySelector('.sqr').classList.contains('play'));
  read = await readQr();
  check('the QR code leads to the support page when it is still', read === SUPPORT_URL, read);
  const href = await page.getAttribute('.support-link', 'href');
  check('the link leads where the QR code does', href === SUPPORT_URL, href);

  check('Support opens with its link focused', await page.locator('.support-link.focus').count() === 1, await focused());
  const popup = page.waitForEvent('popup', { timeout: 5000 }).catch(() => null);
  await page.keyboard.press('Enter');
  const opened = await popup;
  check('Cross on the link opens the support page', !!opened && opened.url() === SUPPORT_URL, opened && opened.url());
  check('Support stays open under it', await focused() === 'igorwojda.com/donate/da', await focused());
  if (opened) await opened.close();
  await page.keyboard.press('Escape');
  check('Circle closes Support', await focused() === null, await focused());

  // Less motion asked for: the finished picture at once.
  await page.emulateMedia({ reducedMotion: 'reduce' });
  check('with reduced motion the heart is still', await heart.evaluate(el => !el.getAnimations().length), 'it pulses');
  // Cross suppresses its synthetic click until the release window has passed.
  await page.waitForFunction(() => performance.now() >= clickSuppressUntil);
  await heart.click();
  check('with reduced motion the QR code is still', !await playing(), 'it plays');
} finally {
  await browser.close();
  app.kill();
  other.close();
  rmSync(root, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
