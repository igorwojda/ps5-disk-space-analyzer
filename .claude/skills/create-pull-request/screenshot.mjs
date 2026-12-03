// Drives the app in headless Chromium at the PS5's 1920x1080 and saves
// screenshots. Run it from a folder where `npm i playwright` was done.
//
//   node screenshot.mjs <url> <out-dir> <step>...
//
// Steps run in order:
//   <key>        press a key, as Playwright names it (Enter, Escape, ArrowDown, e, q, m, ' ')
//   <key>*<n>    press it n times
//   wait:<ms>    wait that long
//   shot:<name>  save <out-dir>/<name>.png
//   js:<code>    run <code> in the page, for a state no key reaches
//
// Example: node screenshot.mjs http://localhost:8900/ out/before Enter wait:6000 shot:folders e shot:files
import { createRequire } from 'node:module';
import { mkdirSync } from 'node:fs';

const { chromium } = createRequire(process.cwd() + '/')('playwright');
const [url, outDir, ...steps] = process.argv.slice(2);
if (!url || !outDir || !steps.length) {
  console.error('usage: node screenshot.mjs <url> <out-dir> <step>...');
  process.exit(2);
}
mkdirSync(outDir, { recursive: true });

const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
await page.goto(url);
await page.waitForTimeout(1500);  // fonts, language and the first render
for (const step of steps) {
  if (step.startsWith('wait:')) await page.waitForTimeout(Number(step.slice(5)));
  else if (step.startsWith('js:')) await page.evaluate(step.slice(3));
  else if (step.startsWith('shot:')) {
    const path = `${outDir}/${step.slice(5)}.png`;
    await page.screenshot({ path });
    console.log(path);
  } else {
    const [key, n = '1'] = step.split('*');
    for (let i = 0; i < Number(n); i++) {
      await page.keyboard.press(key);
      await page.waitForTimeout(300);  // let the move or slide animation finish
    }
  }
}
await browser.close();
