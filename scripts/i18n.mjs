#!/usr/bin/env node
// Translations: lists the English texts of the web UI and checks the language
// files in web/i18n/ against them (see web/i18n.js for how they are used).
//
//   node scripts/i18n.mjs keys          every text, with where it is used, as JSON (stdout)
//   node scripts/i18n.mjs check         each language file: missing or unknown texts,
//                                       placeholders, plural forms, button names
//   node scripts/i18n.mjs prune         drops texts no longer in the source from every file
//
// Texts are the first arguments of t('...'), tn(n, '...', '...') and N_('...')
// in web/*.js and web/report.html, and every entry of web/server_text.js.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const web = path.join(root, 'web');
const langDir = path.join(web, 'i18n');
const LANGS = ['ar', 'bn', 'de', 'es', 'fa', 'fr', 'hi', 'hu', 'id', 'it', 'ja', 'ko', 'pl', 'pt-BR', 'ru', 'th', 'tr', 'vi', 'zh-CN', 'zh-TW'];
const BUTTONS = ['Cross', 'Circle', 'Square', 'Triangle'];

// A JS string literal starting at src[i] (' or "): [value, index after it].
function readString(src, i) {
  const q = src[i];
  let j = i + 1;
  while (j < src.length && src[j] !== q) j += src[j] === '\\' ? 2 : 1;
  return [Function(`return ${src.slice(i, j + 1)}`)(), j + 1];
}

// The arguments of a call whose '(' is at src[i], as source text, split at top-level commas.
function readArgs(src, i) {
  const args = [];
  let depth = 0, start = i + 1, j = i;
  for (; j < src.length; j++) {
    const c = src[j];
    if (c === "'" || c === '"' || c === '`') {
      if (c === '`') { j = src.indexOf('`', j + 1); continue; }
      j = readString(src, j)[1] - 1;
    } else if (c === '(' || c === '[' || c === '{') depth++;
    else if (c === ')' || c === ']' || c === '}') {
      depth--;
      if (depth === 0) { args.push(src.slice(start, j).trim()); break; }
    } else if (c === ',' && depth === 1) { args.push(src.slice(start, j).trim()); start = j + 1; }
  }
  return args;
}

const literal = (a) => (/^'(?:[^'\\]|\\.)*'$/.test(a) || /^"(?:[^"\\]|\\.)*"$/.test(a) ? readString(a, 0)[0] : null);

function collect() {
  const keys = new Map();  // key -> { one, plural, uses: [file:line], code }
  const problems = [];
  const add = (key, where, code, one) => {
    const k = keys.get(key) || { key, uses: [], code: [] };
    if (one != null) { k.plural = true; k.one = one; }
    k.uses.push(where);
    if (k.code.length < 2) k.code.push(code);
    keys.set(key, k);
  };
  const files = fs.readdirSync(web).filter((f) => f.endsWith('.js') && f !== 'server_text.js' && f !== 'i18n.js')
    .concat('report.html');
  for (const f of files) {
    const src = fs.readFileSync(path.join(web, f), 'utf8');
    const lineOf = (i) => src.slice(0, i).split('\n').length;
    const re = /(?<![\w.$])(t|tn|N_)\(/g;
    let m;
    while ((m = re.exec(src))) {
      // Not in a comment.
      const lineStart = src.lastIndexOf('\n', m.index) + 1, before = src.slice(lineStart, m.index);
      if (before.includes('//') || /^\s*\*/.test(before)) continue;
      const at = m.index + m[0].length - 1;
      const args = readArgs(src, at);
      const where = `${f}:${lineOf(m.index)}`;
      const code = src.split('\n')[lineOf(m.index) - 1].trim().slice(0, 200);
      if (m[1] === 'tn') {
        const one = literal(args[1] || ''), other = literal(args[2] || '');
        if (one == null || other == null) problems.push(`${where}: tn() needs two string literals: ${code}`);
        else add(other, where, code, one);
      } else {
        const s = literal(args[0] || '');
        if (s == null) {
          // t(CONST[k]) and t(variable) show N_-marked texts.
          if (m[1] === 'N_' || /^['"`]/.test(args[0] || '')) problems.push(`${where}: ${m[1]}() needs a string literal: ${code}`);
        } else add(s, where, code);
      }
    }
  }
  const st = fs.readFileSync(path.join(web, 'server_text.js'), 'utf8');
  const SERVER_TEXT = Function(`${st}; return SERVER_TEXT;`)();
  // A server text with {n} is a count: it has plural forms.
  for (const s of SERVER_TEXT) add(s, 'server_text.js', 'text the payload sends', /\{n\}/.test(s) ? s : null);
  return { keys, problems };
}

const placeholders = (s) => [...String(s).matchAll(/\{(\w+)\}/g)].map((m) => m[1]).sort().join(',');
const bolds = (s) => (String(s).match(/\*\*/g) || []).length;

function check() {
  const { keys, problems } = collect();
  let errors = problems.length;
  for (const p of problems) console.log('source: ' + p);
  for (const lang of LANGS) {
    const file = path.join(langDir, lang + '.json');
    if (!fs.existsSync(file)) { console.log(`${lang}: no file`); errors++; continue; }
    let dict;
    try { dict = JSON.parse(fs.readFileSync(file, 'utf8')); } catch (e) { console.log(`${lang}: not valid JSON: ${e.message}`); errors++; continue; }
    const cats = new Intl.PluralRules(lang).resolvedOptions().pluralCategories;
    const out = [];
    for (const [key, k] of keys) {
      const v = dict[key];
      if (v == null || v === '') { out.push(`missing: ${key}`); continue; }
      const want = placeholders(key);
      const forms = k.plural || (typeof v === 'object') ? v : { other: v };
      if (k.plural && typeof v !== 'object') {
        if (cats.length > 1) { out.push(`plural needs ${cats.join('/')}: ${key}`); continue; }
      }
      const list = typeof forms === 'object' ? Object.entries(forms) : [['other', forms]];
      if (k.plural && typeof v === 'object') {
        for (const c of cats) if (!v[c]) out.push(`plural form "${c}" missing: ${key}`);
        for (const c of Object.keys(v)) if (!cats.includes(c)) out.push(`plural form "${c}" is not used in ${lang}: ${key}`);
      }
      for (const [form, s] of list) {
        if (typeof s !== 'string') { out.push(`not text (${form}): ${key}`); continue; }
        // A plural form may leave {n} out ("one file" written as a word).
        const got = placeholders(s), has = got.split(',');
        const need = k.plural ? want.split(',').filter((x) => x !== 'n' || has.includes('n')).join(',') : want;
        if (got !== need) out.push(`placeholders {${got}} instead of {${need}} (${form}): ${key}`);
        for (const b of BUTTONS) {
          const n = (key.match(new RegExp(`\\b${b}\\b`, 'g')) || []).length;
          if (n && (s.match(new RegExp(`\\b${b}\\b`, 'g')) || []).length !== n) out.push(`button name ${b} must stay as is (${form}): ${key}`);
        }
        if (bolds(s) !== bolds(key)) out.push(`**bold** marks differ (${form}): ${key}`);
      }
    }
    for (const key of Object.keys(dict)) if (!keys.has(key)) out.push(`unknown (not in the source): ${key}`);
    const n = keys.size, missing = out.filter((x) => x.startsWith('missing')).length;
    console.log(`${lang}: ${n - missing}/${n} translated${out.length ? `, ${out.length} problems` : ''}`);
    for (const x of out.slice(0, 40)) console.log('  ' + x);
    if (out.length > 40) console.log(`  ... ${out.length - 40} more`);
    errors += out.length;
  }
  process.exit(errors ? 1 : 0);
}

function prune() {
  const { keys } = collect();
  for (const lang of LANGS) {
    const file = path.join(langDir, lang + '.json');
    if (!fs.existsSync(file)) continue;
    const dict = JSON.parse(fs.readFileSync(file, 'utf8'));
    const kept = {};
    for (const k of Object.keys(dict)) if (keys.has(k)) kept[k] = dict[k];
    fs.writeFileSync(file, JSON.stringify(kept, null, 2) + '\n');
  }
}

const [cmd] = process.argv.slice(2);
if (cmd === 'keys') {
  const { keys, problems } = collect();
  for (const p of problems) console.error('source: ' + p);
  const list = [...keys.values()].map((k) => ({ key: k.key, ...(k.plural ? { plural: true, one: k.one } : {}), uses: k.uses.slice(0, 3), code: k.code }));
  const json = JSON.stringify(list, null, 1);
  console.log(json);
  console.error(`${list.length} texts, ${list.filter((k) => k.plural).length} with plural forms`);
} else if (cmd === 'check') check();
else if (cmd === 'prune') prune();
else { console.error('usage: node scripts/i18n.mjs keys | check | prune'); process.exit(2); }
