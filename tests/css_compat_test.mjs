// SPDX-License-Identifier: GPL-3.0-or-later
// The styles keep to what the oldest supported browser knows: the PS5 browser on
// firmware 3.00-5.50 is WebKit 610 (Safari 14.0). It has no gap in a flex box and
// no inset and no overflow-wrap: anywhere, and drops a whole rule when one
// selector in its list is unknown (PS5-176). A newer browser shows none of this, so the styles are read as text.
//
//   node tests/css_compat_test.mjs
import { readFileSync, readdirSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const WEB = join(dirname(fileURLToPath(import.meta.url)), '..', 'web');

// Every rule of a style sheet, those in @media too: { line, selectors, props }.
function rules(css) {
  const text = css.replace(/\/\*[\s\S]*?\*\//g, (c) => c.replace(/[^\n]/g, ' '));
  const out = [];
  // A block with no block inside it; what an @media holds is matched on its own.
  for (const m of text.matchAll(/([^{};]+)\{([^{}]*)\}/g)) {
    const at = m.index + m[1].length - m[1].trimStart().length;
    const props = {};
    for (const d of m[2].split(';')) {
      const i = d.indexOf(':');
      if (i > 0) props[d.slice(0, i).trim().toLowerCase()] = d.slice(i + 1).trim();
    }
    out.push({ line: text.slice(0, at).split('\n').length, selectors: m[1].trim().split(/\s*,\s*(?![^(]*\))/), props });
  }
  return out;
}

const GAP = /^(grid-)?(row-|column-)?gap$/;
const INSET = /^inset(-|$)/;
const NEW_SELECTOR = /:has\(|:focus-visible/;
const isGrid = (r) => /^(inline-)?grid$/.test(r.props.display || '');

// The parts of a selector's last element, and what stands before it.
function parts(selector) {
  const all = selector.split(/\s*[\s>+~]\s*/);
  return { last: all.pop().match(/[.#]?[\w-]+|\[[^\]]*\]|:+[\w-]+(\([^)]*\))?/g) || [], before: all.join(' ') };
}
// Whether `selector` only matches elements that `grid` (a display: grid rule) matches.
function within(selector, grid) {
  const a = parts(selector), b = parts(grid);
  return a.before.endsWith(b.before) && b.last.every((p) => a.last.includes(p));
}

// What an old browser would not understand in a style sheet: ["line: what"].
function problems(css) {
  const all = rules(css), grids = all.filter(isGrid).flatMap((r) => r.selectors);
  const breaks = all.filter((r) => r.props['word-break'] === 'break-word').flatMap((r) => r.selectors);
  const out = [];
  for (const r of all) {
    const name = r.selectors.join(', ');
    for (const p of Object.keys(r.props)) {
      if (INSET.test(p)) out.push(`${r.line}: ${name} { ${p} } -- use top, right, bottom and left`);
      const grid = r.props.display ? isGrid(r) : r.selectors.every((s) => grids.some((g) => within(s, g)));
      if (GAP.test(p) && !grid) out.push(`${r.line}: ${name} { ${p} } -- not a grid: use margins`);
    }
    if (r.props['overflow-wrap'] === 'anywhere' && !r.selectors.every((s) => breaks.includes(s))) {
      out.push(`${r.line}: ${name} { overflow-wrap: anywhere } -- add word-break: break-word`);
    }
    if (r.selectors.length > 1 && NEW_SELECTOR.test(name)) out.push(`${r.line}: ${name} -- give the new selector a rule of its own`);
  }
  return out;
}

let failed = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : ` -- ${detail}`));
  failed += !ok;
};

// The check itself: what it must catch, and what it must let through.
for (const [css, count] of [
  ['.a { display: flex; gap: 4px; }', 1],
  ['.a { display: flex; } .a { column-gap: 4px; }', 1],
  ['@media (max-width: 9px) { .a { row-gap: 4px } }', 1],
  ['.a { display: grid; } .a.b { display: flex; gap: 4px; }', 1],
  ['.a { display: grid; } .c .d { gap: 4px; }', 1],
  ['.a { position: absolute; inset: 0; }', 1],
  ['.a { inset-inline: 0; }', 1],
  ['.a:hover, .a:focus-visible { color: red; }', 1],
  ['.a { overflow-wrap: anywhere; }', 1],
  ['.a { overflow-wrap: anywhere; } .a, .b { word-break: break-word; }', 0],
  ['.a { display: grid; gap: 4px; } .a.b { gap: 2px; }', 0],
  ['.a { box-shadow: inset 0 0 0 2px red; clip-path: inset(0); } /* gap: 4px; */', 0],
  ['.a:hover { color: red; } .a:focus-visible { color: red; }', 0],
]) {
  const got = problems(css);
  check(`the check ${count ? 'catches' : 'allows'}: ${css}`, got.length === count, got.join('; ') || 'nothing found');
}

for (const file of readdirSync(WEB).filter((f) => /\.(css|html|js)$/.test(f))) {
  const text = readFileSync(join(WEB, file), 'utf8');
  let found = [];
  if (file.endsWith('.css')) found = problems(text);
  if (file.endsWith('.html')) {
    // Blank lines keep each style sheet's line numbers those of the file.
    for (const m of text.matchAll(/<style[^>]*>([\s\S]*?)<\/style>/g)) {
      found.push(...problems('\n'.repeat(text.slice(0, m.index).split('\n').length - 1) + m[1]));
    }
  }
  if (/\.(html|js)$/.test(file)) {
    // Styles written from scripts: style="...", cssText and style.gap.
    text.split('\n').forEach((l, i) => {
      if (/(style="|cssText\s*=)[^"]*\b(gap|inset(-\w+)*)\s*:/.test(l) || /\.style\.(gap|rowGap|columnGap|inset\w*)\b/.test(l)) {
        found.push(`${i + 1}: gap or inset in an inline style`);
      }
    });
  }
  check(`web/${file} keeps to what firmware 3.00's browser knows`, !found.length, '\n       line ' + found.join('\n       line '));
}
process.exit(failed ? 1 : 0);
