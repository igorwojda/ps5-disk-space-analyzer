// Disk Space Analyzer web UI: translations (loaded first, before update.js and
// app.js; web/report.html gets a copy of it from the payload).
//
// The English text is the key. Every language but English has a file
// web/i18n/<code>.json, an object from the English text to its translation:
//
//   t('Delete {name}?', { name })   ->  "Usunąć {name}?" with name filled in
//   tn(n, '{n} file', '{n} files')  ->  the plural form for n; {n} is n written
//                                       for the language (1,234 / 1 234)
//   ts(e.message)                   ->  text the payload sent (errors, reasons):
//                                       matched against SERVER_TEXT, web/server_text.js
//   N_('Text')                      ->  'Text' unchanged: marks text kept in a constant
//                                       and translated where it is shown, t(CONST[k])
//
// A plural entry in a language file is an object keyed by the plural category
// (Intl.PluralRules: zero, one, two, few, many, other), under the English
// "other" text: { "{n} files": { "one": "{n} plik", "few": "{n} pliki", "many": "{n} plików", "other": "{n} pliku" } }.
// Text missing from a file shows in English.
//
// One English word with two meanings gets a context before a "|", which only
// the key holds: t('verb|Update') shows "Update" in English and has its own
// translation, while the plain 'Update' is the game folder (a noun).
//
// Rules for text in the source (scripts/i18n.mjs checks them):
// - The first arguments of t(), tn() and N_() are plain '...' string literals, so
//   the key list can be read from the source.
// - Values go in {name} placeholders, never by joining strings: word order differs.
// - Cross, Circle, Square and Triangle are the button names that glyphText()
//   draws as the buttons' symbols: a translation keeps those words unchanged.
// - **bold** stays **bold**.
// - Names (settings, section headings, options, buttons, menu entries, hints-bar
//   actions, tabs, headings) are English title case ("Check for Updates", "Log Out",
//   "Turn On / Off"); descriptions, messages, toasts, dialog titles and other
//   sentences are sentence case, but a name quoted in one keeps its case. Changing
//   a name's case is a key rename in every web/i18n/<code>.json.
// - Each language writes names the way the PS5 system software does in it: title
//   case where its UI uses it, its own convention otherwise. One style per language.
//
// The layout is always left to right, in every language (index.html dir="ltr").
'use strict';

// Every language, by its code (the file name), in its own name. English first,
// then by code: the order of the language list in Settings.
const LANGS = {
  en: 'English',
  ar: 'العربية',
  bn: 'বাংলা',
  de: 'Deutsch',
  es: 'Español',
  fa: 'فارسی',
  fr: 'Français',
  hi: 'हिन्दी',
  hu: 'Magyar',
  id: 'Bahasa Indonesia',
  it: 'Italiano',
  ja: '日本語',
  ko: '한국어',
  pl: 'Polski',
  'pt-BR': 'Português (Brasil)',
  ru: 'Русский',
  th: 'ไทย',
  tr: 'Türkçe',
  vi: 'Tiếng Việt',
  'zh-CN': '简体中文',
  'zh-TW': '繁體中文',
};

const LANG_KEY = 'dsa.lang';  // the language last shown: the offline screen has no settings to read
let LANG = 'en';
let DICT = {};

const N_ = (s) => s;

// A language tag (en-GB, zh-Hant-HK, pt-PT, es-419) as one of LANGS, or ''.
function matchLang(tag) {
  if (!tag) return '';
  const t = String(tag).replace(/_/g, '-').toLowerCase();
  for (const code of Object.keys(LANGS)) if (code.toLowerCase() === t) return code;
  const base = t.split('-')[0];
  if (base === 'zh') return /-(tw|hk|mo|hant)\b/.test(t) ? 'zh-TW' : 'zh-CN';
  if (base === 'pt') return 'pt-BR';
  return LANGS[base] ? base : '';
}

// The language to show for the setting `pref` ('auto' or a code). Auto: the
// console's own language when the page is open on the PS5 (`systemLang`, from
// the payload), else the language of the device showing the page; English when
// neither is one of LANGS.
function resolveLang(pref, systemLang) {
  if (pref && pref !== 'auto' && LANGS[pref]) return pref;
  const tags = [systemLang].concat(navigator.languages || [], navigator.language);
  for (const tag of tags) {
    const code = matchLang(tag);
    if (code) return code;
  }
  return 'en';
}

// The language last shown on this device, for before the settings are read.
function cachedLang() {
  try { return LANGS[localStorage.getItem(LANG_KEY)] ? localStorage.getItem(LANG_KEY) : ''; } catch (e) { return ''; }
}

// Loads a language's file and makes it the one shown. English, or a file that
// cannot be read, shows English.
async function setLang(code) {
  if (!LANGS[code]) code = 'en';
  let dict = {};
  if (code !== 'en') {
    try {
      const r = await fetch('/i18n/' + code + '.json');
      if (r.ok) dict = await r.json(); else code = 'en';
    } catch (e) { code = 'en'; }
  }
  LANG = code;
  DICT = dict;
  plurals = null;
  numbers = {};
  document.documentElement.lang = code;
  try { localStorage.setItem(LANG_KEY, code); } catch (e) { /* no storage */ }
}

// Puts values into {name} placeholders.
function fill(s, vars) {
  if (!vars) return s;
  return s.replace(/\{(\w+)\}/g, (m, k) => (k in vars ? String(vars[k]) : m));
}

// The English text of a key: without its context ("verb|Update" is "Update").
const english = (s) => s.replace(/^[a-z][a-z ]*\|/, '');

function t(s, vars) {
  const v = DICT[s];
  return fill(typeof v === 'string' && v ? v : english(s), vars);
}

// The plural category of n in the language shown. Intl.PluralRules where the
// browser has it, else the same rules for the languages here.
let plurals = null;
function pluralOf(n) {
  if (!plurals) {
    try { plurals = new Intl.PluralRules(LANG); } catch (e) { plurals = { select: (x) => fallbackPlural(LANG, x) }; }
  }
  return plurals.select(n);
}
function fallbackPlural(lang, n) {
  const i = Math.floor(Math.abs(n)), m10 = i % 10, m100 = i % 100, int = i === Math.abs(n);
  switch (lang.split('-')[0]) {
    case 'ja': case 'ko': case 'zh': case 'th': case 'vi': case 'id': return 'other';
    case 'fr': case 'pt': return i === 0 || i === 1 ? 'one' : 'other';
    case 'hi': case 'bn': case 'fa': return i === 0 || n === 1 ? 'one' : 'other';
    case 'pl':
      if (!int) return 'other';
      if (i === 1) return 'one';
      return m10 >= 2 && m10 <= 4 && !(m100 >= 12 && m100 <= 14) ? 'few' : 'many';
    case 'ru':
      if (!int) return 'other';
      if (m10 === 1 && m100 !== 11) return 'one';
      return m10 >= 2 && m10 <= 4 && !(m100 >= 12 && m100 <= 14) ? 'few' : 'many';
    case 'ar':
      if (!int) return 'other';
      if (i === 0) return 'zero';
      if (i === 1) return 'one';
      if (i === 2) return 'two';
      if (m100 >= 3 && m100 <= 10) return 'few';
      return m100 >= 11 ? 'many' : 'other';
    default: return n === 1 ? 'one' : 'other';
  }
}

// `one` and `other` are the English forms; the key is `other`. vars.n is n,
// written for the language, unless vars gives its own.
function tn(n, one, other, vars) {
  const v = DICT[other];
  let s;
  if (v && typeof v === 'object') s = v[pluralOf(n)] || v.other || other;
  else if (typeof v === 'string' && v) s = v;
  else s = english(n === 1 ? one : other);
  return fill(s, Object.assign({ n: fmtNum(n) }, vars));
}

// Numbers in the language's way (1,234.5 / 1 234,5), always in Latin digits:
// the layout and the font are the same for every language.
let numbers = {};
function fmtNum(v, digits = 0) {
  const k = digits;
  if (!numbers[k]) {
    try {
      numbers[k] = new Intl.NumberFormat(LANG + '-u-nu-latn', { minimumFractionDigits: digits, maximumFractionDigits: digits });
    } catch (e) {
      numbers[k] = { format: (x) => Number(x).toFixed(digits) };
    }
  }
  return numbers[k].format(v);
}

// Text the payload sent, in English: its translation when it is one of
// SERVER_TEXT (web/server_text.js). A template's {placeholders} match any text,
// which is itself looked up again ("untouched for {0}" holds "40 days").
let serverRes = null;
function ts(msg) {
  if (msg == null || msg === '') return msg;
  msg = String(msg);
  if (typeof DICT[msg] === 'string' && DICT[msg]) return DICT[msg];
  if (LANG === 'en' || typeof SERVER_TEXT === 'undefined') return msg;
  if (!serverRes) {
    serverRes = SERVER_TEXT.filter((s) => /\{\w+\}/.test(s)).map((s) => {
      const names = [];
      const src = s.split(/(\{\w+\})/).map((p) => {
        const m = /^\{(\w+)\}$/.exec(p);
        if (m) { names.push(m[1]); return '([\\s\\S]+?)'; }
        return p.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
      }).join('');
      return { key: s, re: new RegExp('^' + src + '$'), names };
    });
  }
  for (const r of serverRes) {
    const m = r.re.exec(msg);
    if (!m) continue;
    const vars = {};
    r.names.forEach((name, i) => { vars[name] = ts(m[i + 1]); });
    // A number placeholder named n picks the plural form.
    const v = DICT[r.key];
    if (v && typeof v === 'object' && 'n' in vars) return fill(v[pluralOf(Number(vars.n))] || v.other || r.key, vars);
    return fill(typeof v === 'string' && v ? v : r.key, vars);
  }
  return msg;
}
