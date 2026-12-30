// Disk Space Analyzer web UI.
//
// Screens: home (pick storage) -> scanning -> browse (select) -> review -> deleting
// or moving. Square on home (or the menu) exports a report: pick one drive or
// all of them, the console scans them (reporting screen), and the HTML file
// with every folder and file is downloaded or saved on a drive. Cut (review screen or menu) keeps the items; Triangle (or the menu)
// pastes them into the open folder. Move to sends them to another storage.
// Browse has up to five tabs: Folders, Biggest Files, Games and Apps (each
// title's folders on every volume, added up) and Clean Up (likely leftovers,
// each with its reason: safe ones first, then ones to check). Games and Apps
// show only when the scanned storage holds a folder of one.
// Opened while the payload is not running, the page comes from the browser's
// application cache (index.html's manifest) and shows the offline screen,
// which reloads by itself once the payload answers.
// Self update (Update card on home, updating screen) lives in update.js; the
// dialog and the toast are components of their own (dialog.js, toast.js).
//
// Input, all mapped to the same actions:
//   D-pad / arrow keys      move focus          Cross / Enter      open, confirm
//   Circle / Esc / browser back                  back; on home closes the app
//   Square / Space          select             Triangle / Tab     review & clean, paste
//   L1 R1 / Q E             switch tab         L2 R2 / PgUp PgDn  page
//   Options / M             menu
// Every screen lists its buttons in the hints bar at the bottom, in one order:
// Cross, Circle, Square, Triangle, D-pad, left stick.
// Browse lists have a menu bar above them (Select All, Sort, Show on Biggest
// Files, Rescan, then the Map or Rings button at the bar's right end):
// Up from the first row moves focus into it, Down goes back to the list.
// Up from the menu bar moves focus onto the tabs, where Left and Right switch
// tab like L1 and R1; Down goes back to the menu bar.
//   Left stick / mouse      cursor: hover focuses, Cross/click acts on what is under it
// The Gamepad API is used when the browser offers it; otherwise the PS5
// browser's own key events and cursor clicks do the job. The PS5 browser
// sends some buttons as function keys: Triangle F1, Square F2, L1 F5, R1 F6,
// L2 F7, R2 F8. Left unhandled, L1 makes the browser go back.
'use strict';

let VIS = 10;              // list rows on screen, fewer with bigger text
let RVIS = 10;             // review screen list rows (no menu bar above it)
let GVIS = 4;              // Games tab: game rows on screen (cover and a line per kind of data)
let PVIS = 6;              // Games tab: an open game's folder rows (two lines of details)
let BVIS = 5;              // Biggest Files: file cards (icon, game and place)
let CVIS = 4;              // Clean Up: cards (name, two lines of reason, game and place)
const HOLD_MS = 1200;      // hold Cross this long to delete
const TAU = Math.PI * 2;

const $ = (s) => document.querySelector(s);
const esc = (s) => String(s).replace(/[&<>"']/g, (c) =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
// A stable name for an element a test tool acts on: what it shows (a path,
// a title ID), never its place in the list (data-i), so a tool that redraws
// the list still finds the same row after a tab switch, a sort or a rescan.
// The kind (row, seg, storage) keeps a row and its chart segment apart.
const testIdAttr = (kind, x) => {
  const k = x && (x.path || x.cid || x.id);
  return k != null && k !== '' ? ` data-testid="${esc(kind + ':' + k)}"` : '';
};

const SIZE_UNITS = [N_('KB'), N_('MB'), N_('GB'), N_('TB'), N_('PB')];
function fmtSize(b) {
  if (!b) return t('Zero KB');
  let v = b, i = 0;
  while (v >= 1000 && i < 5) { v /= 1000; i++; }
  if (i === 0) return tn(b, '{n} byte', '{n} bytes');
  return t('{size} {unit}', { size: fmtNum(v, v >= 100 ? 0 : v >= 10 ? 1 : 2), unit: t(SIZE_UNITS[i - 1]) });
}
const fmtCount = (n) => fmtNum(Number(n));
const fmtPct = (f) => fmtNum(f * 100, f >= 0.1 ? 0 : 1) + '%';

async function api(path, method = 'GET', body) {
  // X-DSA: the server takes changes only with it, which other sites' pages cannot send.
  const opt = { method, cache: 'no-store', headers: method === 'GET' ? {} : { 'X-DSA': '1' } };
  if (body != null) { opt.body = body; opt.headers['Content-Type'] = 'application/x-www-form-urlencoded'; }
  const r = await fetch(path, opt);
  let j = {};
  try { j = await r.json(); } catch (e) { /* empty body */ }
  if (r.status === 401 && path !== '/api/info') needPassword();  // set (or changed) on the PS5 meanwhile
  if (!r.ok) { const e = new Error(j.error || 'HTTP ' + r.status); e.status = r.status; e.data = j; throw e; }
  return j;
}

// ================================================================ icons

const ICON = {
  heart: '<svg class="gear heart" viewBox="0 0 34 34"><path fill="#ff3549" d="M17 31C14 28 2 20 2 12C2 3 12 0 17 7C22 0 32 3 32 12C32 20 20 28 17 31Z"/></svg>',
  folder: '<svg viewBox="0 0 40 40"><rect y="5" width="18" height="9" rx="2.5" fill="#3f7fc4"/><rect y="9" width="40" height="27" rx="3.5" fill="#58a6ff"/></svg>',
  lock: '<svg viewBox="0 0 30 30"><path d="M9 13V9a6 6 0 0 1 12 0v4" fill="none" stroke="rgba(255,255,255,.35)" stroke-width="3"/><rect x="4" y="13" width="22" height="15" rx="3" fill="rgba(255,255,255,.35)"/></svg>',
  box: '<svg viewBox="0 0 30 30"><rect x="1.5" y="1.5" width="27" height="27" rx="6.5" fill="none" stroke="rgba(255,255,255,.45)" stroke-width="2.5"/></svg>',
  checked: '<svg viewBox="0 0 30 30"><rect width="30" height="30" rx="7" fill="#5cd67b"/><path d="M7 15.5l5.5 5.5L23.5 9" fill="none" stroke="#fff" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/></svg>',
  gear: '<svg class="gear" viewBox="0 0 24 24"><path fill="currentColor" d="M19.4 13a7.5 7.5 0 0 0 0-2l2.1-1.6-2-3.5-2.5 1a7.6 7.6 0 0 0-1.7-1L15 3.2h-4l-.4 2.7a7.6 7.6 0 0 0-1.7 1l-2.5-1-2 3.5L6.6 11a7.5 7.5 0 0 0 0 2l-2.2 1.6 2 3.5 2.5-1a7.6 7.6 0 0 0 1.7 1l.4 2.7h4l.4-2.7a7.6 7.6 0 0 0 1.7-1l2.5 1 2-3.5zM13 15.5a3.5 3.5 0 1 1 0-7 3.5 3.5 0 0 1 0 7z" transform="translate(-1 0)"/></svg>',
  report: '<svg class="gear" viewBox="0 0 24 24"><path fill="currentColor" d="M6 2h9l5 5v15H6zm8 1.5V8h4.5zM9 18h2v-5H9zm3.5 0h2v-8h-2zm3.5 0h2v-3h-2z" fill-rule="evenodd"/></svg>',
  logout: '<svg class="gear" viewBox="0 0 24 24"><path fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" d="M10 4H5v16h5M14 8l4 4-4 4M18 12H9"/></svg>',
  info: '<svg class="gear" viewBox="0 0 24 24"><path fill="currentColor" fill-rule="evenodd" d="M12 2a10 10 0 1 1 0 20 10 10 0 0 1 0-20zm-1.3 8h2.6v8h-2.6zm1.3-4.6a1.6 1.6 0 1 1 0 3.2 1.6 1.6 0 0 1 0-3.2z"/></svg>',
  warn: '<svg class="gear" viewBox="0 0 24 24"><path fill="currentColor" fill-rule="evenodd" d="M12 2 1 21h22zm-1.3 7h2.6v6h-2.6zm0 7.5h2.6V19h-2.6z"/></svg>',
  update: '<svg class="gear" viewBox="0 0 24 24"><path fill="currentColor" d="M10.5 3h3v8.2l3.1-3.1 2.1 2.1L12 16.9l-6.7-6.7 2.1-2.1 3.1 3.1zM4 18.5h16V21H4z"/></svg>',
  sort: '<svg viewBox="0 0 24 24"><path d="M7 4v15M3 15l4 4 4-4" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"/><path d="M14 6h7M14 12h5M14 18h3" stroke="currentColor" stroke-width="2.6" stroke-linecap="round"/></svg>',
  filter: '<svg viewBox="0 0 24 24"><path d="M3 4h18l-7 8.5V19l-4 2v-8.5z" fill="currentColor"/></svg>',
  prev: '<svg viewBox="0 0 24 24"><path d="M15 4l-8 8 8 8" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"/></svg>',
  next: '<svg viewBox="0 0 24 24"><path d="M9 4l8 8-8 8" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"/></svg>',
  rescan: '<svg viewBox="0 0 24 24"><path d="M20 12a8 8 0 1 1-2.34-5.66" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round"/><path d="M21.5 2.5v8h-8z" fill="currentColor"/></svg>',
  map: '<svg viewBox="0 0 24 24"><path d="M3 3h10v11H3zM15 3h6v6h-6zM15 11h6v10h-6zM3 16h10v5H3z" fill="currentColor"/></svg>',
  rings: '<svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="5.2" fill="none" stroke="currentColor" stroke-width="2.6"/><path d="M12 1.5A10.5 10.5 0 0 1 22.5 12h-3A7.5 7.5 0 0 0 12 4.5zM22.5 12A10.5 10.5 0 0 1 4.6 19.4l2.1-2.1A7.5 7.5 0 0 0 19.5 12z" fill="currentColor"/></svg>',
  partial: '<svg viewBox="0 0 30 30"><rect x="1.5" y="1.5" width="27" height="27" rx="6.5" fill="none" stroke="#5cd67b" stroke-width="2.5"/><rect x="8" y="13" width="14" height="4" rx="2" fill="#5cd67b"/></svg>',
};

// File icons by type: the file page in the type's color with a white mark on
// it. web/report.html has the same icons; keep the two in step, and the
// payload's FileTypeOf() for the types Biggest Files can show alone.
// Packages are .pkg (installed games, dumps) and downloads in progress; .ffpkg
// is a disk image (UFS, for ShadowMountPlus) like .ffpfs and .exfat. Files
// beside a package (app.si install data, app.crc, app.pbm) and trophy data
// (.ucp) are data. A save is any file in a save folder, as the payload's
// IsSavePath() says: the files Protect Game Saves keeps.
const FILE_EXT = {};
for (const [kind, exts] of Object.entries({
  pkg: 'pkg', disk: 'exfat ffpkg ffpfs ffpfsc iso img', exe: 'elf self sprx prx lnk', pup: 'pup',
  image: 'dds png jpg jpeg webp gif bmp', video: 'mp4 mkv webm mov avi m4v', audio: 'at9 mp3 wav flac ogg m4a aac',
  archive: 'zip rar 7z tar gz xz', db: 'db db-wal db-shm sqlite pdb rif idx si crc pbm ucp localstorage localstorage-wal localstorage-shm', text: 'json sfo xml ini plist txt log lst md cfg conf',
})) for (const e of exts.split(' ')) FILE_EXT[e] = kind;

const SAVE_DIR = /(^|\/)(savedata[^/]*|np_cloud_save)(\/|$)/i;
// `where` is any path that holds the file: its own or its folder's. `save`:
// the payload says it is a save (Playden's saves are not in a savedata folder).
function fileKind(name, where = '', save = false) {
  if (/\/\.(spotlight-v100|fseventsd)(\/|$)/i.test(where)) return 'junk';   // macOS indexes on USB drives
  let n = String(name).toLowerCase();
  if (n.startsWith('._') || n === '.ds_store') return 'junk';
  if (save || SAVE_DIR.test(where)) return 'save';
  if (n === 'eboot.bin') return 'exe';
  if (/^download\d*\.dat$/.test(n)) return 'pkg';   // a game being downloaded
  n = n.replace(/\.(backup|bak|old|before-hide|\d+)$/, '');   // a copy or rotated log: go by the name before
  const dot = n.lastIndexOf('.');
  return (dot > 0 && FILE_EXT[n.slice(dot + 1)]) || 'file';
}

const FILE_ICON = (() => {
  const W = '#fff', GREY = '#d5dfec', GREY_FOLD = '#97a8bd', LINE = '#6b7f98', DASH = '#8fa3bb';
  const bar = (y, w) => `<rect x="12" y="${y}" width="${w}" height="2.6" rx="1.3" fill="${LINE}"/>`;
  const kinds = {
    pkg: ['#4f6bed', '#3149c4', (c) => `<path d="M20 16l8 4v10l-8 4-8-4V20z" fill="${W}"/><path d="M12 20l8 4 8-4M20 24v10" fill="none" stroke="${c}" stroke-width="1.6" stroke-linejoin="round"/>`],
    disk: ['#0f9488', '#0a6a62', (c) => `<circle cx="20" cy="25" r="8" fill="${W}"/><circle cx="20" cy="25" r="2.4" fill="${c}"/>`],
    exe: ['#ea6a0c', '#b34e06', () => `<path d="M12.5 19.5l5.5 5-5.5 5" fill="none" stroke="${W}" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/><path d="M20.5 30h7" stroke="${W}" stroke-width="3" stroke-linecap="round"/>`],
    pup: ['#0891b2', '#066a83', () => `<path d="M20 15.5v11M14.5 21.5l5.5 5.5 5.5-5.5" fill="none" stroke="${W}" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/><path d="M13 32h14" stroke="${W}" stroke-width="3" stroke-linecap="round"/>`],
    save: ['#db2777', '#a11a57', (c) => `<path d="M12 17h13l3 3v13H12z" fill="${W}"/><rect x="15" y="17" width="8" height="5" fill="${c}"/><rect x="15" y="26" width="10" height="7" rx="1" fill="${c}"/>`],
    image: ['#16a34a', '#0f7a36', () => `<circle cx="16" cy="19.5" r="2.6" fill="${W}"/><path d="M11 33l6.5-8 4 4.5 3-3.5L29 33z" fill="${W}"/>`],
    video: ['#dc2626', '#a51b1b', () => `<path d="M16 17.5l11 7.5-11 7.5z" fill="${W}" stroke="${W}" stroke-width="1.5" stroke-linejoin="round"/>`],
    audio: ['#9333ea', '#6d22b3', () => `<rect x="18" y="16" width="2.6" height="14.5" fill="${W}"/><path d="M18 16l9 2.5V23l-9-2.5z" fill="${W}"/><circle cx="16" cy="30.5" r="3.6" fill="${W}"/>`],
    archive: ['#a16207', '#774704', (c) => `<path d="M18 4h2v2h-2zM20 6h2v2h-2zM18 8h2v2h-2zM20 10h2v2h-2zM18 12h2v2h-2zM20 14h2v2h-2z" fill="${W}"/><rect x="16.5" y="17" width="7" height="10" rx="1.6" fill="${W}"/><rect x="18.5" y="22" width="3" height="3" fill="${c}"/>`],
    db: ['#64748b', '#475569', (c) => `<path d="M12.5 18.5v12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3v-12" fill="${W}"/><ellipse cx="20" cy="18.5" rx="7.5" ry="3" fill="${W}"/><path d="M12.5 18.5c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3M12.5 24.5c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3" fill="none" stroke="${c}" stroke-width="1.4"/>`],
    text: [GREY, GREY_FOLD, () => bar(16, 16) + bar(21, 16) + bar(26, 16) + bar(31, 10)],
    junk: [null, null, () => `<path d="M7 2h18l8 8v28H7z" fill="none" stroke="${DASH}" stroke-width="1.6" stroke-dasharray="3 2.2"/><path d="M25 2v8h8" fill="none" stroke="${DASH}" stroke-width="1.6"/><circle cx="15" cy="30" r="2.3" fill="${DASH}"/><rect x="19" y="29.2" width="9" height="2.6" rx="1.3" fill="${DASH}"/>`],
    file: [GREY, GREY_FOLD, () => ''],
  };
  const out = {};
  for (const [k, [c, f, mark]] of Object.entries(kinds)) {
    const page = c ? `<path d="M7 2h18l8 8v28H7z" fill="${c}"/><path d="M25 2v8h8z" fill="${f}"/>` : '';
    out[k] = `<svg viewBox="0 0 40 40">${page}${mark(c)}</svg>`;
  }
  return out;
})();

const fileIcon = (name, where, save) => FILE_ICON[fileKind(name, where, save)];

function driveIcon(kind) {
  if (kind === 'usb') return '<svg viewBox="0 0 90 90"><rect x="27" y="4" width="36" height="24" rx="4" fill="#8d9bb0"/><rect x="18" y="25" width="54" height="61" rx="11" fill="#e6eefa"/></svg>';
  if (kind === 'folder') return '<svg viewBox="0 0 90 90"><rect y="12" width="40" height="18" rx="5" fill="#a9b8cc"/><rect y="22" width="90" height="58" rx="8" fill="#e6eefa"/></svg>';
  if (kind === 'system') return '<svg viewBox="0 0 90 90"><rect y="14" width="90" height="62" rx="9" fill="#e6eefa"/><rect x="14" y="28" width="62" height="5" fill="#8d9bb0"/><rect x="14" y="43" width="62" height="5" fill="#8d9bb0"/><rect x="14" y="58" width="62" height="5" fill="#8d9bb0"/></svg>';
  const led = kind === 'ext' ? '#4ade80' : '#8d9bb0';
  return `<svg viewBox="0 0 90 90"><rect y="23" width="90" height="45" rx="9" fill="#e6eefa"/><circle cx="72" cy="45" r="5" fill="${led}"/><rect x="11" y="42" width="40" height="6" fill="#8d9bb0"/></svg>`;
}

const GLYPH = {
  cross: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626" stroke="rgba(255,255,255,.25)"/><path d="M12.5 12.5l15 15M12.5 27.5l15-15" stroke="#8fb8f0" stroke-width="3.4" stroke-linecap="round"/></svg>',
  circle: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626" stroke="rgba(255,255,255,.25)"/><circle cx="20" cy="20" r="8.5" fill="none" stroke="#ff7b8a" stroke-width="3.4"/></svg>',
  square: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626" stroke="rgba(255,255,255,.25)"/><rect x="12" y="12" width="16" height="16" rx="1.5" fill="none" stroke="#f0a0d8" stroke-width="3.4"/></svg>',
  triangle: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626" stroke="rgba(255,255,255,.25)"/><path d="M20 10.5l10 17H10z" fill="none" stroke="#5be0b5" stroke-width="3.4" stroke-linejoin="round"/></svg>',
  options: '<svg class="glyph" viewBox="0 0 40 40"><rect x="2" y="6" width="36" height="28" rx="8" fill="#0a1626" stroke="rgba(255,255,255,.25)"/><path d="M12 14h16M12 20h16M12 26h16" stroke="#dfe7f2" stroke-width="2.6"/></svg>',
  dpad: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626"/><path d="M16 7h8v9h9v8h-9v9h-8v-9H7v-8h9z" fill="#dfe7f2"/></svg>',
  lstick: '<svg class="glyph" viewBox="0 0 40 40"><circle cx="20" cy="20" r="19" fill="#0a1626"/><circle cx="20" cy="20" r="12" fill="none" stroke="#dfe7f2" stroke-width="3"/><text x="20" y="25" text-anchor="middle" font-size="14" font-weight="700" fill="#dfe7f2" font-family="Lato,sans-serif">L</text></svg>',
  l1: '<span class="glyph wide">L1</span>', r1: '<span class="glyph wide">R1</span>',
  l2: '<span class="glyph wide">L2</span>', r2: '<span class="glyph wide">R2</span>',
};

// ================================================================ settings

// The console's own browser.
const ON_PS5 = /PlayStation/i.test(navigator.userAgent);

// The page was opened on the PS5 itself (the tile opens 127.0.0.1), not from another device.
const LOCAL = /^(localhost|127\.|\[::1\])/.test(location.hostname);

// Kept by the payload in /data/disk-space-analyzer/settings.json, shared by every
// device: deleting the file brings back the defaults. route: Remote Management
// has its own, which only the PS5 may use.
// The Settings screen shows them as cards, two per row, in this order, under
// the title of their section (SET_SECTIONS; display unless set). kind:
// switch (on/off), choice (one button per value) or stepper (- value +).
// when: shown only while it returns true.
const SETTINGS = [
  // list: one button with the value, Cross opens a list to choose from.
  { key: 'lang', label: N_('Language'), kind: 'list', values: ['auto'].concat(Object.keys(LANGS)), def: 'auto',
    show: (v) => (v === 'auto' ? t('System: {lang}', { lang: LANGS[resolveLang('auto', systemLang())] }) : LANGS[v]),
    desc: N_('System uses the language of the console, or of the device showing the app.') },
  { key: 'textSize', label: N_('Interface Size'), kind: 'stepper', values: [0.5, 0.6, 0.7, 0.8, 0.9, 1, 1.1, 1.2, 1.3, 1.4, 1.5], def: 1,
    show: (v) => fmtNum(Math.round(v * 100)) + '%',
    desc: N_('Makes all text and list rows bigger or smaller. Useful when sitting far from the TV.') },
  { key: 'theme', label: N_('Theme'), kind: 'choice', values: ['blue', 'black', 'contrast'], def: 'blue',
    show: (v) => ({ blue: t('Blue'), black: t('Pure Black'), contrast: t('High Contrast') })[v],
    desc: N_('Colours of the app. Pure Black suits OLED TVs, High Contrast is easiest to read.') },
  // Locked off on a firmware the patch has no offsets for. A saved "on" is kept
  // in settings.json, so an app update that adds the firmware turns it back on.
  { key: 'fullscreen', label: N_('Full Screen'), kind: 'switch', values: [false, true], def: false, ps5: true,
    locked: () => !fullscreenSupported(),
    desc: () => (fullscreenSupported() ? t('Hides the browser address bar and toolbar, so the app fills the whole screen.')
                                       : fullscreenUnsupportedText()) },
  { key: 'remote', label: N_('Remote Management'), section: 'remote', kind: 'switch', values: [false, true], def: false, route: '/api/remote', local: true,
    desc: (v) => (v ? t('Phones and computers on your network can open the app.')
                    : t('Turn on to let phones and computers on your network open the app.')),
    addr: (v) => (v ? t('Address: {address}', { address: remoteUrl() }) : '') },  // none while off, as in the status bar
  // Password: other devices type it once, then their browser keeps them signed
  // in. Shown here, so it can be read out to whoever opens the app. Only while
  // Remote Management is on: with it off, no other device gets in anyway.
  // From /api/info, which tells it only to the PS5; set through /api/password.
  { key: 'password', label: N_('Password'), section: 'remote', kind: 'switch', values: [false, true], def: false, route: '/api/password', local: true,
    when: () => settings.remote,
    desc: (v) => (v ? t('Phones and computers type this password once, and their browser remembers it:')
                    : t('Turn on to ask phones and computers for a password before they open the app.')),
    addr: (v) => (v && serverInfo && serverInfo.password ? t('Password: {password}', { password: serverInfo.password }) : '') },
  // Shown as Protect Game Saves, so its switch is the opposite of the stored
  // deleteSaves (invert). Protected: save folders can't be selected, and a
  // delete keeps every save folder, even inside a selected folder (the payload
  // checks too).
  { key: 'deleteSaves', label: N_('Protect Game Saves'), section: 'danger', kind: 'switch', invert: true, values: [false, true], def: false,
    desc: (v) => (v ? t('Game save folders can be selected and deleted like any other folder. Trophies and user profiles stay protected.')
                    : t('Game save folders are kept: they cannot be selected, and deleting a folder keeps the saves inside it.')) },
].filter((d) => (!d.ps5 || ON_PS5) && (!d.local || LOCAL));
const SET_SECTIONS = [['display', N_('section|Display')], ['remote', N_('Remote Management')], ['danger', N_('section|Danger')]];

// The cards Settings shows now; S.sfocus is an index into it.
const shownSettings = () => SETTINGS.filter((d) => !d.when || d.when());

// Rows of indexes into shownSettings(), two cards a row; a section starts a new row.
function settingRows() {
  const list = shownSettings(), rows = [];
  list.forEach((d, i) => {
    const last = rows[rows.length - 1];
    if (last && last.length < SET_COLS && list[last[0]].section === d.section) last.push(i);
    else rows.push([i]);
  });
  return rows;
}

const settings = {};
let savedSettings = {};       // settings.json, as the payload last sent it
let settingsLoaded = false;   // ... and whether it did

async function loadSettings() {
  try {
    savedSettings = await api('/api/settings');
    settingsLoaded = true;
    await moveOldSettings();
  } catch (e) { /* the defaults */ }
  for (const d of SETTINGS)  // Remote Management: from /api/info
    if (!d.route) settings[d.key] = d.values.includes(savedSettings[d.key]) ? savedSettings[d.key] : d.def;
  if (SORTS[savedSettings.sort]) S.sort = savedSettings.sort;
  if (savedSettings.chart === 'map' || savedSettings.chart === 'rings') S.chart = savedSettings.chart;
}

async function saveSetting(key, v) {
  savedSettings = await api(`/api/settings?key=${key}&value=${encodeURIComponent(v)}`, 'POST');
}

// Older builds kept settings in the browser: moved into settings.json once,
// unless the file has its own value already.
async function moveOldSettings() {
  let old;
  try {
    old = JSON.parse(localStorage.getItem('dsa.settings')) || {};
    if (localStorage.getItem('dsa.fullscreenAsked')) old.fullscreenAsked = true;
  } catch (e) { return; }
  for (const [k, v] of Object.entries(old)) {
    if (k in savedSettings) continue;
    try { await saveSetting(k, v); } catch (e) { /* not a setting any more */ }
  }
  try { localStorage.removeItem('dsa.settings'); localStorage.removeItem('dsa.fullscreenAsked'); } catch (e) { /* no storage */ }
}

const THEME_KEY = 'dsa.theme';  // read by index.html before the page is drawn
const ROWS_H = 714, ROW_GAP = 6, ROWS_END = 928;
let LIST_H = ROWS_H;       // browse list height, below the menu bar
function applySettings() {
  const root = document.documentElement;
  const fs = settings.textSize;
  const rowH = Math.round(66 * fs);
  root.style.setProperty('--fs', fs);
  const tallH = Math.round(112 * fs), gameH = Math.round(170 * fs), fileH = Math.round(140 * fs);
  const cleanH = Math.round(150 * fs);
  root.style.setProperty('--row', rowH + 'px');
  root.style.setProperty('--row-tall', tallH + 'px');
  root.style.setProperty('--row-game', gameH + 'px');
  root.style.setProperty('--row-file', fileH + 'px');
  root.style.setProperty('--row-clean', cleanH + 'px');
  // Browse: the path line sits above the panel, which starts lower by its
  // height; the menu bar sits between the panel title and the list.
  const pathH = Math.round(44 * fs);
  root.style.setProperty('--path-h', pathH + 'px');
  const menuTop = 148 + pathH + Math.round(52 * fs), menuH = Math.round(56 * fs);
  const listTop = menuTop + menuH + 14;
  LIST_H = ROWS_END - listTop;
  root.style.setProperty('--menu-top', menuTop + 'px');
  root.style.setProperty('--menu-h', menuH + 'px');
  root.style.setProperty('--list-top', listTop + 'px');
  root.style.setProperty('--list-h', LIST_H + 'px');
  // Browse, the rings: below the name above them (two lines and the game's,
  // as tall as the map's, app.css .ctitle) and above the warnings under them
  // (.cinfo), as big as fits up to their usual size, centred in the space.
  const ringsTop = 132 + pathH + Math.round(126 * fs) + 8;
  const ringsEnd = 1080 - 116 - Math.round(4 * 1.25 * 22 * fs) - 8;
  const ringsSz = Math.min(740 - 100 * fs, ringsEnd - ringsTop);
  root.style.setProperty('--rings-top', Math.round(ringsTop + (ringsEnd - ringsTop - ringsSz) / 2) + 'px');
  root.style.setProperty('--rings-sz', ringsSz + 'px');
  // The text in their hole, smaller when the rings are (big interface
  // sizes), so it stays inside: a hole of 160 px fits it at size 1.
  root.style.setProperty('--rings-fs', Math.min(fs, Math.floor(0.3 * ringsSz / 160 * 100) / 100));
  VIS = Math.floor((LIST_H + ROW_GAP) / (rowH + ROW_GAP));
  PVIS = Math.floor((LIST_H + ROW_GAP) / (tallH + ROW_GAP));
  GVIS = Math.floor((LIST_H + ROW_GAP) / (gameH + ROW_GAP));
  BVIS = Math.floor((LIST_H + ROW_GAP) / (fileH + ROW_GAP));
  CVIS = Math.floor((LIST_H + ROW_GAP) / (cleanH + ROW_GAP));
  RVIS = Math.floor((ROWS_H + ROW_GAP) / (rowH + ROW_GAP));
  root.dataset.theme = settings.theme;
  try { localStorage.setItem(THEME_KEY, settings.theme); } catch (e) { /* no storage */ }
  // From 140% the home buttons would run into the title: they drop their icons.
  root.dataset.compact = fs >= 1.4 ? '1' : '';
  const meta = document.querySelector('meta[name="theme-color"]');
  if (meta) meta.content = settings.theme === 'blue' ? '#081d36' : '#000000';
  clampList('focus', 'scroll', S.node ? S.node.children.length : 0);
  clampList('bfocus', 'bscroll', S.biggest.length, BVIS);
  clampList('cfocus', 'cscroll', S.clean.length, CVIS);
  clampList('rfocus', 'rscroll', S.marked.size, RVIS);
  clampList('gfocus', 'gscroll', S.gameList.length, GVIS);
  clampList('pfocus', 'pscroll', S.game ? S.game.parts.length : 0, PVIS);
  clampList('nfocus', 'nscroll', S.gnode ? S.gnode.children.length : 0);
}

// The console's own language, when the page is open on the PS5 itself.
const systemLang = () => (LOCAL && serverInfo ? serverInfo.systemLang : '');
// Shows the language the Language setting asks for.
const applyLang = () => setLang(resolveLang(settings.lang, systemLang()));

// A flag for each language (LANGS), drawn here: the console's browser has no
// emoji font. A language spoken in many countries gets one of them: English
// the UK, Arabic Saudi Arabia, Spanish Spain, Persian Iran. 30x20, simplified.
const LANG_FLAGS = (() => {
  const W = '#fff';
  const svg = (body) => `<svg class="flag" viewBox="0 0 30 20" preserveAspectRatio="none">${body}</svg>`;
  const rows = (cols) => cols.map((c, i) => `<rect y="${(20 / cols.length) * i}" width="30" height="${20 / cols.length + 0.05}" fill="${c}"/>`).join('');
  const columns = (cols) => cols.map((c, i) => `<rect x="${10 * i}" width="10.05" height="20" fill="${c}"/>`).join('');
  const star = (cx, cy, r, fill, rot = 0) => {
    const pts = [];
    for (let k = 0; k < 10; k++) {
      const a = rot + (Math.PI / 5) * k - Math.PI / 2, rr = k % 2 ? r * 0.382 : r;
      pts.push(`${(cx + rr * Math.cos(a)).toFixed(2)},${(cy + rr * Math.sin(a)).toFixed(2)}`);
    }
    return `<polygon points="${pts.join(' ')}" fill="${fill}"/>`;
  };
  return {
    en: svg('<rect width="30" height="20" fill="#012169"/><path d="M0 0L30 20M30 0L0 20" stroke="#fff" stroke-width="4"/>' +
      '<path d="M0 0L30 20M30 0L0 20" stroke="#C8102E" stroke-width="1.5"/><path d="M15 0V20M0 10H30" stroke="#fff" stroke-width="6"/>' +
      '<path d="M15 0V20M0 10H30" stroke="#C8102E" stroke-width="3.4"/>'),
    ar: svg('<rect width="30" height="20" fill="#006C35"/><path d="M8 7.5h14M10 10h10" stroke="#fff" stroke-width="1.3" stroke-linecap="round"/>' +
      '<path d="M8.5 13.5h13" stroke="#fff" stroke-width="1"/>'),
    bn: svg('<rect width="30" height="20" fill="#006A4E"/><circle cx="13.5" cy="10" r="6" fill="#F42A41"/>'),
    de: svg(rows(['#000', '#DD0000', '#FFCE00'])),
    es: svg('<rect width="30" height="20" fill="#AA151B"/><rect y="5" width="30" height="10" fill="#F1BF00"/>'),
    fa: svg(rows(['#239F40', W, '#DA0000']) + '<circle cx="15" cy="10" r="2" fill="none" stroke="#DA0000" stroke-width="0.9"/>'),
    fr: svg(columns(['#002395', W, '#ED2939'])),
    hi: svg(rows(['#FF9933', W, '#138808']) + '<circle cx="15" cy="10" r="2.6" fill="none" stroke="#000080" stroke-width="0.7"/>'),
    hu: svg(rows(['#CE2939', W, '#477050'])),
    id: svg(rows(['#FF0000', W])),
    it: svg(columns(['#009246', W, '#CE2B37'])),
    ja: svg('<rect width="30" height="20" fill="#fff"/><circle cx="15" cy="10" r="6" fill="#BC002D"/>'),
    ko: svg('<rect width="30" height="20" fill="#fff"/><path d="M10 10a5 5 0 0 1 10 0z" fill="#CD2E3A"/><path d="M10 10a5 5 0 0 0 10 0z" fill="#0047A0"/>' +
      '<circle cx="12.5" cy="10" r="2.5" fill="#CD2E3A"/><circle cx="17.5" cy="10" r="2.5" fill="#0047A0"/>' +
      '<path d="M4 4.5l3-2.2M4.8 5.6l3-2.2M5.6 6.7l3-2.2M26 4.5l-3-2.2M25.2 5.6l-3-2.2M24.4 6.7l-3-2.2M4 15.5l3 2.2M4.8 14.4l3 2.2M5.6 13.3l3 2.2' +
      'M26 15.5l-3 2.2M25.2 14.4l-3 2.2M24.4 13.3l-3 2.2" stroke="#000" stroke-width="0.7"/>'),
    pl: svg(rows([W, '#DC143C'])),
    'pt-BR': svg('<rect width="30" height="20" fill="#009C3B"/><path d="M15 2.5L27 10 15 17.5 3 10z" fill="#FFDF00"/>' +
      '<circle cx="15" cy="10" r="4.4" fill="#002776"/>'),
    ru: svg(rows([W, '#0039A6', '#D52B1E'])),
    th: svg('<rect width="30" height="20" fill="#A51931"/><rect y="3.33" width="30" height="13.34" fill="#F4F5F8"/>' +
      '<rect y="6.67" width="30" height="6.66" fill="#2D2A4A"/>'),
    tr: svg('<rect width="30" height="20" fill="#E30A17"/><circle cx="11.5" cy="10" r="5" fill="#fff"/><circle cx="12.8" cy="10" r="4" fill="#E30A17"/>' +
      star(18.2, 10, 2.3, W, -Math.PI / 2)),
    vi: svg('<rect width="30" height="20" fill="#DA251D"/>' + star(15, 10, 6, '#FFFF00')),
    'zh-CN': svg('<rect width="30" height="20" fill="#DE2910"/>' + star(5, 5, 3, '#FFDE00') + star(10, 2, 1, '#FFDE00', 0.4) +
      star(12, 4, 1, '#FFDE00', 0.8) + star(12, 7, 1, '#FFDE00', 0) + star(10, 9, 1, '#FFDE00', 0.4)),
    'zh-TW': svg('<rect width="30" height="20" fill="#FE0000"/><rect width="15" height="10" fill="#000095"/>' +
      star(7.5, 5, 3.4, W) + '<circle cx="7.5" cy="5" r="1.9" fill="#000095"/><circle cx="7.5" cy="5" r="1.6" fill="#fff"/>'),
    auto: '<svg class="flag globe" viewBox="0 0 24 24"><circle cx="12" cy="12" r="9.5" fill="none" stroke="currentColor" stroke-width="2"/>' +
      '<path d="M2.5 12h19M12 2.5c-3.2 3-3.2 16 0 19M12 2.5c3.2 3 3.2 16 0 19" fill="none" stroke="currentColor" stroke-width="1.7"/></svg>',
  };
})();
const langFlag = (v) => LANG_FLAGS[v] || '';

// Language: every language in its own name, in a grid; the current one has a check.
function chooseLang(i) {
  const d = shownSettings()[i];
  const names = d.values.map((v) => (v === 'auto' ? t('System: {lang}', { lang: LANGS[resolveLang('auto', systemLang())] }) : LANGS[v]));
  const cur = d.values.indexOf(settings[d.key]);
  showDialog({
    title: t('Language'), cols: 3, lead: 1, list: true, buttons: names.concat(t('Close')), icons: d.values.map(langFlag),
    focus: Math.max(0, cur), current: cur, cancel: names.length,
    onChoose: (k) => { if (k < names.length && d.values[k] !== settings[d.key]) setSetting(d, d.values[k]); },
  });
}

// Step a setting through its values; applied (and saved) at once.
function stepSetting(i, dir) {
  const d = shownSettings()[i];
  const k = d.values.indexOf(settings[d.key]) + dir;
  if (k < 0 || k >= d.values.length) return;
  setSetting(d, d.values[k]);
}

// Cross on a card's control (part): flip a switch, pick a value, or step.
function activateSetting(i, part) {
  const d = shownSettings()[i], v = settings[d.key];
  S.sreveal = true;  // a card that grows (an address, the password) stays in view
  if (d.locked && d.locked()) {
    toast(d.desc());
    return;
  }
  if (d.key === 'password') {
    if (v) askPasswordAction();
    else askNewPassword('');
  } else if (d.kind === 'switch') {
    if (d.key === 'deleteSaves' && !v) askUnprotectSaves(d);
    else setSetting(d, !v);
  } else if (d.kind === 'choice') {
    if (d.values[part] !== v) setSetting(d, d.values[part]);
  } else if (d.kind === 'list') {
    chooseLang(i);
  } else {
    stepSetting(i, part ? 1 : -1);
  }
}

// Game saves are protected unless protection is turned off, after a warning.
function askUnprotectSaves(d) {
  showDialog({
    title: t('Turn off game save protection?'),
    lines: [t('Save folders can then be selected and deleted like any other folder. A deleted save cannot be recovered.'),
            t('Trophies and user profiles stay protected, and uninstalling a game never deletes its saves, whatever this is set to.')],
    buttons: [t('Keep Protected'), t('Turn Off')], cancel: 0, focus: 0, danger: true,
    onChoose: (c) => { if (c === 1) setSetting(d, true); },
  });
}

// Password on: change it, or turn it off.
function askPasswordAction() {
  showDialog({
    title: t('Password'),
    vertical: true,
    buttons: [t('Change Password'), t('Turn Off'), t('Cancel')],
    cancel: 2,
    onChoose: (c) => {
      if (c === 0) askNewPassword(serverInfo ? serverInfo.password : '');
      else if (c === 1) savePassword('');
    },
  });
}

function askNewPassword(value) {
  showDialog({
    title: t('Set a password'),
    lines: [t('Phones and computers type it once, and their browser remembers it. The PS5 itself never asks for it.')],
    input: { value, placeholder: t('Password'), max: 64 },  // kMaxPassword in src/password.h
    buttons: [t('Cancel'), t('Save')], cancel: 0, focus: -1,
    onChoose: (c, d) => {
      if (c !== 1) return;
      const pw = d.input.value.trim();
      if (pw) savePassword(pw);
      else toast(t('Type a password'));
    },
  });
}

// "" turns it off. A new password signs every other device out.
async function savePassword(pw) {
  try {
    const r = await api('/api/password', 'POST', 'password=' + encodeURIComponent(pw));
    if (serverInfo) serverInfo.password = r.password;
    settings.password = !!r.password;
  } catch (e) {
    toast(t('Could not change {setting}: {error}', { setting: t('Password'), error: ts(e.message) }));
  }
  renderStatus();
  render();
}

// Another device, with a password set on the PS5: ask for it over a screen
// that says so, and start again once it is right. Circle asks again.
function needPassword() {
  if (S.screen === 'offline' && S.offline === 'password') return;
  S.screen = 'offline';
  S.offline = 'password';
  fit();
  askPassword('');
}

// warning: why the last try failed (Wrong password), or ''.
function askPassword(warning) {
  showDialog({
    title: t('Enter the password'),
    lines: [t('It is shown on the PS5: Disk Space Analyzer, Settings, Remote Management, Password.')],
    warning, error: !!warning,  // a failed try: red, not a warning's yellow
    input: { value: '', placeholder: t('Password'), type: 'password' },
    buttons: [t('Open')], cancel: -1, focus: -1,
    onChoose: async (c, d) => {
      if (c !== 0) { askPassword(warning); return; }
      try {
        await api('/api/login', 'POST', 'password=' + encodeURIComponent(d.input.value));
        location.reload();
      } catch (e) {
        askPassword(ts(e.message));
      }
    },
  });
}

// What can't be selected: protected locations, and saves unless allowed.
const isLocked = (item) => !!(item.protected || (item.save && !settings.deleteSaves));
const SAVES_LOCKED = N_('Game saves are protected. To delete them, turn off Protect Game Saves in Settings');

// Why an item can't be selected, as [button bar line while it has focus, toast on Square].
// English, translated where shown: t(LOCKS[k][0]).
const LOCKS = {
  mount: [N_('Separate volume · scan it from the storage list'), N_('Separate volume: scan it from the storage list')],
  system: [N_('Read-only: the system partition'), N_('The system partition is read-only: nothing on it can be deleted')],
  saves: [N_('Protected: game saves · change in Settings'), SAVES_LOCKED],
  protected: [N_('Protected: system location'), N_('Protected system location: it cannot be deleted')],
};
function lockReason(item) {
  if (!item) return null;
  if (item.kind === 'game') {
    if (gameMarkState(item) !== 'locked') return null;
    return LOCKS[item.parts.some((p) => p.save && !p.protected) ? 'saves' : 'protected'];
  }
  if (!isLocked(item)) return null;
  return LOCKS[item.mount ? 'mount' : readOnlyScan() ? 'system' : !item.protected ? 'saves' : 'protected'];
}

// Shown at once, taken back if the payload refuses.
async function setSetting(d, v) {
  const old = settings[d.key];
  settings[d.key] = v;
  applySettings();
  if (d.key === 'lang') await applyLang();
  render();
  try {
    if (d.route) settings[d.key] = (await api(`${d.route}?on=${v ? 1 : 0}`, 'POST'))[d.key];
    else await saveSetting(d.key, v);
    if (d.key === 'deleteSaves' && !v) {
      let n = 0;
      for (const [k, m] of S.marked) if (m.save) { S.marked.delete(k); n++; }
      if (n) toast(tn(n, '{n} selected save folder was unselected', '{n} selected save folders were unselected'));
    }
  } catch (e) {
    settings[d.key] = old;
    applySettings();
    if (d.key === 'lang') await applyLang();
    toast(t('Could not change {setting}: {error}', { setting: t(d.label), error: ts(e.message) }));
  }
  renderStatus();
  render();
  // Saved first: the browser closes to switch.
  if (d.key === 'fullscreen' && settings.fullscreen === v) applyFullscreen(false);
}

// ================================================================ full screen

// False when the payload says the patch does not support this console's
// firmware (/api/info fullscreen.supported). True until it answers.
function fullscreenSupported() {
  return !(serverInfo && serverInfo.fullscreen && serverInfo.fullscreen.supported === false);
}

function fullscreenUnsupportedText() {
  const f = serverInfo.fullscreen;
  return parseFloat(f.firmware) > parseFloat(f.newest)
    ? t("Firmware {firmware} isn't supported yet (supported up to {newest}). A future app update may add full screen support for {firmware}.",
        { firmware: f.firmware, newest: f.newest })
    : t("Firmware {firmware} isn't supported yet. A future app update may add full screen support for {firmware}.", { firmware: f.firmware });
}

// The patched browser gives the page the whole 1920x1080 screen.
function browserFullscreen() {
  return window.innerWidth >= 1920 && window.innerHeight >= 1080;
}

// Brings the browser in line with the Full Screen setting. The server closes
// the browser, patches it and opens it again. auto: on start, each time the
// browser opens in a window; the server stops these when one did not take, so
// a patch that fails does not reopen the browser in a loop.
async function applyFullscreen(auto) {
  if (!ON_PS5 || !fullscreenSupported()) return;
  const full = settings.fullscreen;
  if (full === browserFullscreen() || (auto && !full)) return;
  let r;
  try {
    r = await api(`/api/browser-layout?full=${full ? 1 : 0}${auto ? '&auto=1' : ''}`, 'POST');
  } catch (e) {
    toast(t('Could not switch the browser: {error}', { error: ts(e.message) }));
    return;
  }
  if (r.started) toast(full ? t('Switching to full screen…') : t('Switching back to a window…'));
}

// Offered once, on the first start in a windowed browser. The answer is noted as
// fullscreenAsked in settings.json, which Settings does not show. Noted only
// after an answer, so a browser closed on the question asks again.
function askFullscreen() {
  if (!ON_PS5 || !settingsLoaded || savedSettings.fullscreenAsked || settings.fullscreen ||
      browserFullscreen() || S.dialog || !fullscreenSupported()) return;
  showDialog({
    title: t('Use full screen?'),
    lines: [t('The app gets the whole screen, without the browser bar. The browser closes and opens again to switch.'),
            t('You can change it later in Settings, Full Screen.')],
    buttons: [t('Not Now'), t('Full Screen')], cancel: 0, focus: 1,
    onChoose: async (i) => {
      try { await saveSetting('fullscreenAsked', true); } catch (e) { /* asks again next time */ }
      if (i === 1) setSetting(SETTINGS.find((d) => d.key === 'fullscreen'), true);
    },
  });
}

// A screen of its own, opened from home or browse; Circle goes back there.
function openSettings() {
  if (S.screen !== 'settings') S.settingsBack = S.screen;
  S.screen = 'settings';
  S.sfocus = 0;
  S.spart = enterPart(0, 'v');
  S.sreveal = true;
  render();
}

function closeSettings() {
  S.screen = S.settingsBack || 'home';
  render();
}

let appVersion = '';  // from /api/info, once the server answers

// Labels in English, translated where shown: t(ABOUT[i][0]).
const ABOUT = [
  [N_('Author'), 'Igor Wojda'],
  [N_('software|License'), N_('GPL-3.0-or-later (free software)')],
  [N_('Source'), 'github.com/igorwojda/ps5-disk-space-analyzer', 'https://github.com/igorwojda/ps5-disk-space-analyzer'],
  [N_('Feedback'), 'github.com/igorwojda/ps5-disk-space-analyzer/issues', 'https://github.com/igorwojda/ps5-disk-space-analyzer/issues'],
];

function openAbout() {
  showDialog({
    title: 'Disk Space Analyzer', custom: 'about', cancel: 1, focus: 1,
    buttons: [t('Check for Updates'), t('Close')],
    onChoose: (i) => { if (i === 0) checkUpdateManually(); },
  });
}

function openSupport() {
  showDialog({
    custom: 'support', cancel: null, stay: 0,
    buttons: [SUPPORT.url.replace(/^https:\/\/|\/$/g, '')],
    onChoose: () => $('#dialog .support-link').click(),
  });
}

// The QR code plays its 2 s motion once each time Support opens (app.css
// .sqr.play). Without the class it is the finished picture, so anything missing
// or failing here leaves that. A redraw (the focus moved) carries the motion on
// from where it got to, with a negative delay.
const SUPPORT_MS = 2000;
let supportTimer = 0;
function supportQr(d) {
  let play = '';
  try {
    if (d.playedAt == null && !matchMedia('(prefers-reduced-motion: reduce)').matches &&
        CSS.supports('animation-fill-mode', 'both') && CSS.supports('transform', 'rotate(1deg)')) {
      d.playedAt = performance.now();
      clearTimeout(supportTimer);
      supportTimer = setTimeout(() => {
        const el = $('#dialog .sqr');
        if (el) el.classList.remove('play');
      }, SUPPORT_MS + 200);
    }
    const ms = Math.round(performance.now() - d.playedAt);
    if (d.playedAt != null && ms < SUPPORT_MS) play = ` play" style="--t0:${-ms}ms`;
  } catch (e) { /* the finished picture */ }
  return `<div class="sqr${play}">${SUPPORT.qr}</div>`;
}

// ================================================================ state

const TABS = -2;  // S.mfocus while the tab bar has the focus

const S = {
  screen: 'home',
  storages: [], hfocus: 0, hbtn: 0, hreveal: false,
  storage: null, rootId: 0, rootNode: null,
  node: null, tab: 0, focus: 0, scroll: 0,
  biggest: [], bfocus: 0, bscroll: 0,
  clean: [], cstate: 'idle', cfocus: 0, cscroll: 0,  // Clean Up tab: likely leftovers (/api/cleanup)
  btype: '',          // Biggest Files: the file type shown (FILE_TYPES), '' = all
  bquery: '',         // ... and with btype 'name', what the file names hold
  sort: 'size',       // every list but the review one: SORTS, from the menu bar (settings.json)
  chart: 'map',       // beside the lists: 'map' (treemap) or 'rings', from the menu bar (settings.json)
  games: 'idle', allGames: [], gameList: [], gfocus: 0, gscroll: 0,  // Games or Apps tab: its list
  gkind: 2, gsaved: {},  // ... which of the two tabs gameList is for, and the other's place
  game: null, pfocus: 0, pscroll: 0,                  // ... and the open game's folders
  gpart: null, gnode: null, nfocus: 0, nscroll: 0,    // ... and a folder browsed inside one of them
  marked: new Map(),  // path -> item
  rfocus: 0, rscroll: 0,
  rbtn: -1,           // review: focused button (RBTN), -1 = the list
  mfocus: -1,         // browse: focused menu bar button (menuItems()), -1 = the list, TABS = the tab bar
  mauto: false,       // browse: the menu bar has the focus only because the list is empty
  clip: null,         // cut items waiting for a destination folder, on any storage
  clipFrom: null,     // ... and the storage they were cut on
  clipMode: 'cut',    // 'cut' (Cut, Paste) or 'move' (Move to, Move here)
  get dialog() { return dialogs.current; },  // the dialog open (web/dialog.js), or null
  sfocus: 0, spart: 0, sreveal: false,  // settings: focused card, its focused control, scroll it into view
  settingsBack: 'home',                 // ... and the screen Circle returns to
  cursor: false,      // the pointer (left stick / mouse) is in use
  hover: null,        // chart segment under the pointer
  scan: null,         // progress while scanning / deleting
  reportBack: 'home', // screen to return to once the report is made
  resultSeq: 0,
  scanId: '',         // the server's scan the node ids on screen belong to
  update: null,       // GET /api/update: a newer release, and progress while installing it
};

// Review screen buttons: Cut, Move to and Clear side by side, Delete below.
const RBTN = { cut: 0, move: 1, clear: 2, del: 3 };

let loadToken = 0;
let scanCancelled = false;

// ================================================================ helpers

// Lists whose rows are as tall as their text (wrapRows): vis is the most
// rows that fit, and fitRows, once they are drawn, scrolls on as far as the
// focused row needs. Their end needs no stop here: fitRows lines it up.
const WRAP_LISTS = new Set(['scroll', 'nscroll', 'bscroll']);
function clampList(focusKey, scrollKey, count, vis = VIS) {
  S[focusKey] = Math.max(0, Math.min(S[focusKey], count - 1));
  if (S[focusKey] < S[scrollKey]) S[scrollKey] = S[focusKey];
  if (S[focusKey] >= S[scrollKey] + vis) S[scrollKey] = S[focusKey] - vis + 1;
  S[scrollKey] = Math.max(0, Math.min(S[scrollKey], Math.max(0, count - (WRAP_LISTS.has(scrollKey) ? 1 : vis))));
}

// List order, from the menu bar's Sort: by size, name or date, each either
// way. Biggest first is how the server sends lists. Oldest first finds what
// nobody touched for longest, the likeliest to go. A game's date is its newest
// save, else its newest change. Items with no date go last either way.
// English, translated where shown: t(SORTS[k]).
const SORTS = {
  size: N_('Size, Biggest First'), 'size-asc': N_('Size, Smallest First'),
  name: N_('Name, A to Z'), 'name-desc': N_('Name, Z to A'),
  date: N_('Date, Oldest First'), 'date-desc': N_('Date, Newest First'),
};
// The menu bar button, and what panel titles add ("12 GB · 300 files · Z to A").
const SORT_SHORT = { size: N_('Biggest'), 'size-asc': N_('Smallest'), name: N_('A to Z'), 'name-desc': N_('Z to A'), date: N_('Oldest'), 'date-desc': N_('Newest') };
const SORT_META = { size: '', 'size-asc': N_('smallest first'), name: N_('A to Z'), 'name-desc': N_('Z to A'), date: N_('oldest first'), 'date-desc': N_('newest first') };
const sortByDate = () => S.sort.startsWith('date');
// Names compare the way the language shown sorts them, made again when it changes.
let collatorLang = '', collatorObj = null;
const collator = {
  compare(a, b) {
    if (collatorLang !== LANG || !collatorObj) {
      try { collatorObj = new Intl.Collator(LANG, { numeric: true, sensitivity: 'base' }); } catch (e) { collatorObj = new Intl.Collator('en', { numeric: true, sensitivity: 'base' }); }
      collatorLang = LANG;
    }
    return collatorObj.compare(a, b);
  },
};
const itemDate = (x) => (x.kind === 'game' ? x.played || x.changed : x.mtime) || 0;
function sortItems(list) {
  const [key, dir] = S.sort.split('-');
  // Size counts down unless asked to go up; name and date go up unless asked to go down.
  const sign = (key === 'size' ? dir === 'asc' : dir !== 'desc') ? 1 : -1;
  const byName = (a, b) => collator.compare(a.name, b.name);
  const bySize = (a, b) => b.size - a.size || byName(a, b);
  if (key === 'name') list.sort((a, b) => sign * byName(a, b) || bySize(a, b));
  else if (key === 'date') {
    list.sort((a, b) => {
      const da = itemDate(a), db = itemDate(b);
      if (!da !== !db) return da ? -1 : 1;  // undated last
      return sign * (da - db) || bySize(a, b);
    });
  } else list.sort((a, b) => sign * (a.size - b.size) || byName(a, b));
  return list;
}
// Panel titles add the order when it is not by size: "12 GB · 300 files · by name".
const sortMeta = (sort = S.sort) => (SORT_META[sort] ? ` &middot; ${esc(t(SORT_META[sort]))}` : '');

// "3 months ago"; short: "3 mo ago", for the narrow column on the right of a
// row. Times before 2000 are a file system's placeholder, not a real date.
function fmtAgo(time, short) {
  if (!(time > 946684800)) return '';
  const d = Math.max(0, (Date.now() / 1000 - time) / 86400);
  if (d < 1) return t('today');
  if (d < 2) return t('yesterday');
  if (d < 31) return tn(Math.floor(d), '{n} day ago', '{n} days ago');  // short too
  if (d < 365) {
    const v = Math.max(1, Math.floor(d / 30.44));
    return short ? tn(v, '{n} mo ago', '{n} mo ago') : tn(v, '{n} month ago', '{n} months ago');
  }
  const v = Math.floor(d / 365.25);
  return short ? tn(v, '{n} yr ago', '{n} yr ago') : tn(v, '{n} year ago', '{n} years ago');
}

function markedList() {
  return [...S.marked.values()].sort((a, b) => b.size - a.size);
}
function markedBytes() {
  let b = 0;
  for (const m of S.marked.values()) b += m.size;
  return b;
}
// Whether a folder above `path` is in `paths` (a Set or Map by path). Looked up
// folder by folder: a selection can hold every item of a huge folder.
function insideAny(path, paths) {
  for (let i = path.lastIndexOf('/'); i > 0; i = path.lastIndexOf('/', i - 1)) if (paths.has(path.slice(0, i))) return true;
  return false;
}
const isMarked = (item) => S.marked.has(item.path) || insideAny(item.path, S.marked);
function hasMarkedInside(item) {
  if (item.dir === false) return false;
  const base = item.path + '/';
  for (const k of S.marked.keys()) if (k.startsWith(base)) return true;
  return false;
}

// Biggest Files (1) and Clean Up (4): flat lists of items found anywhere on the drive.
function fileTab(t = S.tab) {
  if (t === 1) return { fk: 'bfocus', sk: 'bscroll', list: S.biggest, vis: BVIS };  // file cards: game and place
  if (t === 4) return { fk: 'cfocus', sk: 'cscroll', list: S.clean, vis: CVIS };  // cards: reason, game and place
  return null;
}

function focusedItem() {
  const ft = fileTab();
  if (ft) return ft.list[S[ft.fk]] || null;
  if (isGamesTab()) {
    if (S.gnode) return S.gnode.children[S.nfocus] || null;
    return (S.game ? S.game.parts[S.pfocus] : S.gameList[S.gfocus]) || null;
  }
  return S.node ? S.node.children[S.focus] || null : null;
}

// Games (2) and Apps (3) are the same view over a different part of the list.
function isGamesTab(t = S.tab) { return t === 2 || t === 3; }
function tabList(t) { return sortItems(S.allGames.filter((g) => (g.akind === 'game') === (t === 2))); }
const tabWord = (games, apps) => (S.gkind === 3 ? apps : games);

// Games and Apps show only when one of their titles has a folder on the scanned
// storage. While the titles are still being counted the open tab stays.
function hasTab(t) {
  if (t === 4) return !readOnlyScan();  // always: an empty list says what was looked for
  if (!isGamesTab(t)) return true;
  if (t === S.tab && S.games !== 'ready') return true;
  return S.allGames.some((g) => (g.akind === 'game') === (t === 2) && g.parts.some((p) => p.id != null));
}
function shownTabs() { return [0, 1, 2, 3, 4].filter(hasTab); }

// Switch tabs; between Games and Apps each keeps its own open title and focus.
function setTab(t) {
  if (isGamesTab(t) && t !== S.gkind) {
    S.gsaved[S.gkind] = { gfocus: S.gfocus, gscroll: S.gscroll, gid: S.game ? S.game.gid : '',
      pfocus: S.pfocus, pscroll: S.pscroll, ppath: S.gpart ? S.gpart.path : '', gnode: S.gnode,
      nfocus: S.nfocus, nscroll: S.nscroll };
    ++loadToken;  // a folder still opening belongs to the other tab
    const v = S.gsaved[t] || {};
    S.gkind = t;
    S.gameList = tabList(t);
    S.gfocus = v.gfocus || 0; S.gscroll = v.gscroll || 0;
    S.pfocus = v.pfocus || 0; S.pscroll = v.pscroll || 0;
    S.nfocus = v.nfocus || 0; S.nscroll = v.nscroll || 0;
    S.game = v.gid ? S.gameList.find((g) => g.gid === v.gid) || null : null;
    S.gpart = S.game && v.ppath ? S.game.parts.find((p) => p.path === v.ppath) || null : null;
    S.gnode = S.gpart ? v.gnode : null;
    clampList('gfocus', 'gscroll', S.gameList.length, GVIS);
    clampList('pfocus', 'pscroll', S.game ? S.game.parts.length : 0, PVIS);
  }
  S.tab = t;
}

// Escape text and draw button names (Cross, Square...) as their glyphs.
// Also turns **text** into bold.
const glyphText = (s) => esc(s).replace(/\b(Cross|Circle|Square|Triangle)\b/g,
  (m) => `<span class="ig">${GLYPH[m.toLowerCase()]}</span>`).replace(/\*\*(.+?)\*\*/g, '<b>$1</b>');

// A short message at the bottom (web/toast.js).
const toast = createToast({
  el: () => $('#toast'),
  format: glyphText,
  skip: () => S.offline === 'password' && S.screen === 'offline',  // the password dialog says it all
});

// ================================================================ data flow

async function loadStorages() {
  try { S.storages = await api('/api/storages'); } catch (e) { S.storages = []; toast(t('Could not list storages: {error}', { error: ts(e.message) })); }
  // Home shows internal storages first, then external ones (M.2 and extended
  // storage before USB drives): keep that order here so a card's index is its
  // place on screen.
  S.storages.sort((a, b) => storageRank(a) - storageRank(b));
  S.hfocus = Math.min(S.hfocus, Math.max(0, S.storages.length - 1));
}

// A USB drive or M.2 SSD plugged in or pulled out while home is on screen:
// ask again every few seconds and redraw the cards when the list changed. The
// focus stays on the same drive; a dialog open meanwhile holds the old list.
// It keeps asking while the page is hidden: the console's browser can report
// hidden after coming back, and a drive changed meanwhile would never show.
const STORAGE_POLL_MS = 2000;
let storagePolling = false;
async function pollStorages() {
  if (storagePolling || S.screen !== 'home' || S.dialog) return;
  storagePolling = true;
  let list;
  try { list = await api('/api/storages'); } catch (e) { list = null; }
  storagePolling = false;
  if (!list || S.screen !== 'home' || S.dialog) return;
  list.sort((a, b) => storageRank(a) - storageRank(b));
  const old = S.storages;
  // Free space moves by a few bytes all the time: redraw only when a card would read differently.
  const shown = (l) => l.map((s) => [s.name, s.path, s.kind, fmtSize(s.free), fmtSize(s.total)].join('|')).join('\n');
  if (shown(list) === shown(old)) return;
  const had = new Set(old.map((s) => s.path)), has = new Set(list.map((s) => s.path));
  const added = list.filter((s) => !had.has(s.path)), gone = old.filter((s) => !has.has(s.path));
  const focused = S.hfocus >= 0 ? old[S.hfocus] : null;
  S.storages = list;
  if (focused) {
    const i = list.findIndex((s) => s.path === focused.path);
    S.hfocus = i >= 0 ? i : Math.min(S.hfocus, list.length - 1);
    if (S.hfocus < 0) { S.hfocus = -2; S.hbtn = 0; }  // no drive left: the Other section
  }
  const names = (l) => l.map((s) => ts(s.name)).join(', ');
  if (added.length) toast(t('Connected: {names}', { names: names(added) }));
  else if (gone.length) toast(t('Removed: {names}', { names: names(gone) }));
  render();
}
setInterval(pollStorages, STORAGE_POLL_MS);

// `at` ({name, index, scroll}): the row to come back to after a change. The
// item by name when it is still there, else the row it was in.
function rowAt(children, at, offset = 0) {
  const i = at.name ? children.findIndex((c) => c.name === at.name) : -1;
  return i >= 0 ? i : Math.max(0, (at.index || 0) - offset);
}

// A folder with more items than one reply lists (api.cpp, kNodePage) comes in
// pages, sorted by the server: `children` is the page from row `offset` of
// `total`. S.focus and S.scroll count from the page's first row; a place kept
// for later (`at`) counts from the folder's.
const paged = (n) => !!n && n.total > n.children.length;

// A folder, in the list order: the page with the item `focusId`, else with
// the row `at` ({name, index}), else the first.
async function fetchNode(id, focusId, at) {
  const sort = S.sort;
  let q = `/api/node?id=${id}&sort=${sort}`;
  if (focusId != null) q += '&focus=' + focusId;
  if (at && at.name) q += '&name=' + encodeURIComponent(at.name);
  if (at && at.index) q += '&at=' + at.index;
  const n = await api(q);
  if (paged(n) && sort !== S.sort) return fetchNode(id, focusId, at);  // picked meanwhile
  n.sort = S.sort;
  // Whole: sorted here, names by the rules of the language shown.
  if (!paged(n)) sortItems(n.children);
  return n;
}

// Shows the page with row `to` of the open folder, which may be past either
// end of the page on screen; false when it is on this page already.
function turnPage(to) {
  const n = browseList().node;
  if (!paged(n)) return false;
  to = Math.max(0, Math.min(to, n.total - 1));
  if (to >= n.offset && to < n.offset + n.children.length) return false;
  if (n.turning) return true;  // a held button: the page is on its way
  n.turning = true;
  (isGamesTab() ? openGameNode : openNode)(n.id, null, { index: to }).then(() => { n.turning = false; });
  return true;
}
// The menu bar's Previous Page (-1) and Next Page (1).
function stepPage(dir) {
  const n = browseList().node;
  if (!turnPage(n.offset + dir * n.page)) toast(dir < 0 ? t('This is the first page') : t('This is the last page'));
}

// A page sorted before the order was changed: asked for again in the new one,
// around the same item.
function resortPage() {
  const n = browseList().node;
  if (!paged(n) || n.sort === S.sort || n.resorting) return;
  n.resorting = true;
  const f = focusedItem();
  (isGamesTab() ? openGameNode : openNode)(n.id, f ? f.id : null).then(() => { n.resorting = false; });
}

// The server holds no scan any more: it was restarted (a new payload sent)
// while this page kept showing the old one. Scan the drive again and come back
// to the same folder, as when returning to the app.
function scanLost(e) {
  if (e.status !== 404 || e.message !== 'no scan') return false;
  if (S.storage && !restorePlace) toast(t('The app restarted: rescanning this drive'));
  refreshScan();
  return true;
}

async function openNode(id, focusId, at) {
  const token = ++loadToken;
  let n;
  try { n = await fetchNode(id, focusId, at); } catch (e) {
    // Left the scan meanwhile (Circle pressed again, drive removed): the answer
    // is about a scan that is gone, so it says nothing.
    if (token !== loadToken || S.screen !== 'browse') return;
    if (scanLost(e)) return;
    if (e.status === 404 && S.node && id !== S.rootId) return openNode(S.rootId);
    toast(t('Could not open folder: {error}', { error: ts(e.message) }));
    return;
  }
  if (token !== loadToken) return;
  S.node = n;
  S.hover = null;
  S.focus = 0;
  if (focusId != null) {
    const i = n.children.findIndex((c) => c.id === focusId);
    if (i >= 0) S.focus = i;
  } else if (at) S.focus = rowAt(n.children, at, n.offset);
  S.scroll = at && at.scroll != null ? at.scroll - n.offset : Math.max(0, S.focus - (VIS >> 1));
  clampList('focus', 'scroll', n.children.length);
  if (n.id === S.rootId) S.rootNode = n;
  render();
}

async function loadBiggest() {
  const q = S.btype === 'name' ? '&q=' + encodeURIComponent(S.bquery) : '';
  try { S.biggest = sortItems(await api('/api/biggest' + (S.btype ? '?type=' + S.btype + q : ''))); } catch (e) { S.biggest = []; }
  S.bfocus = S.bscroll = 0;
  if (!S.rootNode || S.rootNode.id !== S.rootId) {
    try { S.rootNode = await api('/api/node?id=' + S.rootId); } catch (e) { /* chart only */ }
  }
}

// A game's folders, shaped like list items so selection and review treat them
// like any folder. `cid` is the chart's id for it.
// The install folder's label: "Game (PS5)", "App (PS4)", "App (Payload)". In
// English (it is matched with MAIN_FILES): partName() translates it where shown.
function installLabel(kind, platform) {
  if (kind === 'webapp') return 'App (Payload)';
  const what = kind === 'app' ? 'App' : 'Game';
  return platform ? `${what} (${platform})` : what;
}
function gameItem(g) {
  const title = g.title || g.id;
  const kind = g.kind || 'game';
  const gameFiles = installLabel(kind, g.platform);
  const parts = g.parts.map((p) => ({
    id: p.node != null ? p.node : null, parentId: p.parent != null ? p.parent : -1,
    cid: 'p:' + p.path, gid: g.id, path: p.path, name: p.cat === 'Game' ? gameFiles : p.cat, cat: true, title, volume: p.volume,
    size: p.size, files: p.files, mtime: p.mtime, dir: p.dir !== false, error: p.error, protected: p.protected, save: p.save, warn: p.warn,
    note: p.note, noteSafe: p.noteSafe, uninstall: p.uninstall, removedWith: p.removedWith,
  }));
  // The install folder first, then the rest biggest first (as sent).
  const main = (p) => (MAIN_FILES.includes(p.name) ? 0 : 1);
  parts.sort((a, b) => main(a) - main(b));
  // When it was last played, as near as the files tell: its newest save.
  const newest = (list) => list.reduce((t, p) => Math.max(t, p.mtime || 0), 0);
  return { kind: 'game', akind: kind, id: 'g:' + g.id, cid: 'g:' + g.id, gid: g.id, name: title, sub: g.title ? g.id : '', title: g.title,
           icon: g.icon, size: g.size, files: g.files, dir: true, parts,
           played: newest(parts.filter((p) => p.save)), changed: newest(parts) };
}

let gamesTimer = 0;
async function loadGames() {
  clearTimeout(gamesTimer);
  let r;
  try { r = await api('/api/games'); } catch (e) { gamesTimer = setTimeout(loadGames, 2000); return; }
  const tabsBefore = shownTabs().join();
  // A delete or move resorts the list: the focused game and folder stay focused.
  const fg = S.gameList[S.gfocus], fp = S.game && S.game.parts[S.pfocus];
  S.games = r.state;
  S.allGames = r.games.map(gameItem);
  S.gameList = tabList(S.gkind);
  const gi = fg ? S.gameList.findIndex((g) => g.gid === fg.gid) : -1;
  if (gi >= 0) S.gfocus = gi;
  if (S.game) S.game = S.gameList.find((g) => g.gid === S.game.gid) || null;
  const pi = S.game && fp ? S.game.parts.findIndex((p) => p.path === fp.path) : -1;
  if (pi >= 0) S.pfocus = pi;
  if (S.gpart) {
    const p = S.game && S.game.parts.find((x) => x.path === S.gpart.path);
    if (p) S.gpart = p; else S.gpart = S.gnode = null;
  }
  clampList('gfocus', 'gscroll', S.gameList.length, GVIS);
  clampList('pfocus', 'pscroll', S.game ? S.game.parts.length : 0, PVIS);
  if (gamesPlace) await restoreGames(r.state !== 'counting');
  // Names of games not installed come in from online: asked again until they are all in.
  if (r.state === 'counting') gamesTimer = setTimeout(loadGames, 1000);
  else if (r.namesPending) gamesTimer = setTimeout(loadGames, 2000);
  // The open tab has nothing left on this storage: back to Folders.
  if (!hasTab(S.tab)) { S.tab = 0; S.mfocus = -1; S.hover = null; }
  if (S.screen === 'browse' && (isGamesTab() || shownTabs().join() !== tabsBefore)) render();
}

// Clean Up: asked again while the games are counted (a PS4 copy of a PS5 game
// is found from them). Safe items first, then the ones to check, each group in
// the list order.
let cleanTimer = 0;
async function loadCleanup() {
  clearTimeout(cleanTimer);
  let r;
  try { r = await api('/api/cleanup'); } catch (e) { cleanTimer = setTimeout(loadCleanup, 2000); return; }
  const tabsBefore = shownTabs().join();
  const f = S.clean[S.cfocus];
  S.cstate = r.state;
  S.clean = sortItems(r.items.filter((x) => x.safe)).concat(sortItems(r.items.filter((x) => !x.safe)));
  const i = f ? S.clean.findIndex((x) => x.path === f.path) : -1;
  if (i >= 0) S.cfocus = i;
  clampList('cfocus', 'cscroll', S.clean.length, CVIS);
  if (r.state === 'counting' || r.namesPending) cleanTimer = setTimeout(loadCleanup, 1500);
  if (!hasTab(S.tab)) { S.tab = 0; S.mfocus = -1; S.hover = null; }
  if (S.screen === 'browse' && (S.tab === 4 || shownTabs().join() !== tabsBefore)) render();
}

async function startScan(storage) {
  try { await api('/api/scan?path=' + encodeURIComponent(storage.path), 'POST'); } catch (e) {
    if (!(await driveGone(storage))) toast(t('Could not start the scan: {error}', { error: ts(e.message) }));
    return false;
  }
  S.storage = storage;
  S.marked.clear();
  S.screen = 'scanning';
  S.scan = { items: 0, bytes: 0, current: '' };
  scanCancelled = false;
  render();
  pollScan();
  return true;
}

// Scan progress. The drive it reads can be pulled out meanwhile (often while
// the app is in the background): checked every few seconds, and the scan is
// stopped then. A scan that ends anyway has only what it read before.
let driveChecked = 0;
async function pollScan() {
  let st;
  try { st = await api('/api/status'); } catch (e) { setTimeout(pollScan, 1000); return; }
  if (st.phase === 'scanning') {
    if (st.storage && Date.now() - driveChecked >= STORAGE_POLL_MS) {
      driveChecked = Date.now();
      if ((await driveListed(st.storage)) === false) {
        await api('/api/cancel', 'POST').catch(() => {});
        scanCancelled = true;
      }
    }
    S.scan = st;
    refreshProgress('scan');
    setTimeout(pollScan, 300);
    return;
  }
  // A cancelled refresh keeps the previous scan: back to it, same folder.
  const place = restorePlace;
  restorePlace = null;
  const drive = st.storage || S.storage;  // a cancelled first scan leaves none on the server
  if (drive && (await driveGone(drive))) return;
  if (st.phase === 'ready' && (!scanCancelled || place)) await enterBrowse(st, place);
  else { S.screen = 'home'; await forgetScan(); await loadStorages(); render(); }
}

// Whether the drive is still listed: false once a USB drive or M.2 SSD is
// removed, null when the list cannot be read.
async function driveListed(storage) {
  try { return (await api('/api/storages?path=' + encodeURIComponent(storage.path))).some((s) => s.path === storage.path); } catch (e) { return null; }
}

// The drive is gone: its scan shows files that are not there, so drop it and
// go home. False when it is still there or the list cannot be read (keep what
// is on screen).
async function driveGone(storage) {
  if ((await driveListed(storage)) !== false) return false;
  S.screen = 'home';
  S.storage = null;
  dialogs.dismiss();
  S.marked.clear();
  restorePlace = null;
  await forgetScan();
  await loadStorages();
  toast(t('Removed: {names}', { names: ts(storage.name) }));
  render();
  return true;
}

async function enterBrowse(st, place) {
  S.storage = st.storage;
  S.rootId = st.root;
  S.rootNode = null;
  S.node = null;  // its ids are from the last scan; a key press before the new list loads must not use them
  S.tab = 0;
  S.resultSeq = st.result ? st.result.seq : 0;
  // Nothing listed or selected from another scan may be sent as this one's:
  // after a restart its ids name other files.
  S.scanId = st.scan || '';
  S.marked.clear();
  S.hover = null;
  S.biggest = [];
  // The titles stay until they are counted again, for the tabs; their ids go.
  for (const g of S.allGames) for (const p of g.parts) if (p.id != null) p.id = -1;
  S.screen = 'browse';
  S.mfocus = -1;
  S.game = S.gpart = S.gnode = null;
  S.gfocus = S.gscroll = 0;
  const back = place && place.storage === S.storage.path ? place : null;
  S.gsaved = {};
  S.games = 'counting';  // the scan just ended, so the titles are counted again
  S.gkind = back && back.tab === 3 ? 3 : 2;
  S.gameList = tabList(S.gkind);
  gamesPlace = back && back.gid ? back : null;
  S.clean = [];
  S.cstate = 'counting';
  S.cfocus = S.cscroll = 0;
  loadGames();
  loadCleanup();
  await loadBiggest();
  if (back) {
    S.tab = back.tab || 0;
    if (!hasTab(S.tab)) S.tab = 0;  // its titles are gone from this storage
    const i = back.bpath ? S.biggest.findIndex((x) => x.path === back.bpath) : -1;
    if (i >= 0) { S.bfocus = i; S.bscroll = Math.max(0, i - (BVIS >> 1)); clampList('bfocus', 'bscroll', S.biggest.length, BVIS); }
    await openPath(back.path, back.focus);
  } else {
    await openNode(st.root);
  }
}

// ---------------------------------------------------------------- refresh

// Files may change behind the app's back (another app, another device): a
// rescan brings the drive up to date, then the same folder opens again. Node
// ids change with every scan, so the folder is found again by its path.
const PLACE_KEY = 'dsa.place';
let restorePlace = null;   // where to go once the running rescan ends
let gamesPlace = null;     // the Games tab part of it, once the games are counted

// Everything on screen in every tab: the open folder, the focused file in
// Biggest Files, and in Games the open game, its folder and a folder in it.
function currentPlace() {
  const f = S.node ? S.node.children[S.focus] : null;
  const b = S.biggest[S.bfocus];
  const gf = S.game ? null : S.gameList[S.gfocus];
  const pf = S.game && !S.gpart ? S.game.parts[S.pfocus] : null;
  const nf = S.gnode ? S.gnode.children[S.nfocus] : null;
  return {
    storage: S.storage ? S.storage.path : '', tab: S.tab,
    path: S.node ? S.node.path : '', focus: f ? f.name : '',
    bpath: b ? b.path : '',
    gid: S.game ? S.game.gid : gf ? gf.gid : '', gopen: !!S.game,
    ppath: S.gpart ? S.gpart.path : pf ? pf.path : '', popen: !!S.gpart,
    npath: S.gnode ? S.gnode.path : '', nfocus: nf ? nf.name : '',
  };
}

// Kept so that reopening the tile comes back to the same place too. Not while
// a rescan is coming back to it: that would save the half-restored screen.
function savePlace() {
  if (S.screen !== 'browse' || restorePlace || gamesPlace) return;
  try { localStorage.setItem(PLACE_KEY, JSON.stringify(currentPlace())); } catch (e) { /* no storage */ }
}

// The child folders from `n` down to `path`, by name; null when one is gone,
// or with `nearest` the last folder on the way that is still there.
async function walkTo(n, path, nearest = false) {
  const base = n.path.endsWith('/') ? n.path : n.path + '/';
  if (!path || path === n.path) return n;
  if (!path.startsWith(base)) return nearest ? n : null;
  for (const name of path.slice(base.length).split('/').filter(Boolean)) {
    const find = (list) => list.find((x) => x.name === name && x.dir && !x.mount);
    try {
      const c = find(n.children) || (paged(n) && find((await fetchNode(n.id, null, { name })).children));
      if (!c) return nearest ? n : null;
      n = await fetchNode(c.id);
    } catch (e) { return nearest ? n : null; }
  }
  return n;
}

// Games tab: the game, its folder and the folder inside it, once listed.
// `done`: the count is finished, so what is still missing is gone.
async function restoreGames(done) {
  const p = gamesPlace;
  if (S.game) { gamesPlace = null; return; }  // a game opened by hand meanwhile
  const g = S.gameList.find((x) => x.gid === p.gid);
  if (!g) { if (done) gamesPlace = null; return; }
  if (!p.gopen) {
    S.gfocus = S.gameList.indexOf(g);
    S.gscroll = Math.max(0, S.gfocus - (GVIS >> 1));
    clampList('gfocus', 'gscroll', S.gameList.length, GVIS);
    gamesPlace = null;
    return;
  }
  const part = g.parts.find((x) => x.path === p.ppath);
  if (!part && !done && p.ppath) return;  // its folders are still being counted
  gamesPlace = null;
  S.game = g;
  S.gpart = S.gnode = null;
  S.pfocus = part ? g.parts.indexOf(part) : 0;
  S.pscroll = Math.max(0, S.pfocus - (PVIS >> 1));
  clampList('pfocus', 'pscroll', g.parts.length, PVIS);
  if (!part || !p.popen || part.id == null) return;
  let n;
  try { n = await api('/api/node?id=' + part.id); } catch (e) { return; }
  n = (await walkTo(n, p.npath)) || n;
  if (S.game !== g) return;  // left the game meanwhile
  S.gpart = part;
  await openGameNode(n.id, null, { name: p.nfocus });
}
function loadPlace() {
  try { return JSON.parse(localStorage.getItem(PLACE_KEY)); } catch (e) { return null; }
}

// Open the folder at `path`, walking down from the root by name. A folder that
// is gone (deleted or moved meanwhile) opens the drive root instead.
async function openPath(path, focusName) {
  let root;
  try { root = await api('/api/node?id=' + S.rootId); } catch (e) { return openNode(S.rootId); }
  const n = await walkTo(root, path);
  if (!n) {
    toast(t('{path} no longer exists: showing the drive root', { path: path.slice(root.path.length).replace(/^\//, '') }));
    return openNode(S.rootId);
  }
  return openNode(n.id, null, { name: focusName });
}

// Rescan the open drive and come back to `place` (the folder open now).
async function refreshScan(place = currentPlace()) {
  // Coming back often fires more than one event (visibilitychange, pageshow):
  // a second refresh would be refused as busy and lose the folder to return to.
  if (!S.storage || restorePlace) return false;
  const had = S.marked.size;
  // A selection holds this scan's ids: after a rescan they point elsewhere.
  dialogs.dismiss();
  restorePlace = place;
  if (!(await startScan(S.storage))) {
    restorePlace = null;
    if (!S.storage) return true;  // the drive is gone: home now, nothing to open
    render();
    return false;
  }
  if (had) toast(t('Selection cleared: the drive is being rescanned'));
  return true;
}

// Back in the app after using another one: what was on screen may be stale.
let hiddenAt = 0;
function onReturn() {
  if (S.screen === 'browse' || S.screen === 'review') refreshScan();
  else if (S.screen === 'home') pollStorages();
}
document.addEventListener('visibilitychange', () => {
  if (document.hidden) { hiddenAt = Date.now(); return; }
  if (hiddenAt && Date.now() - hiddenAt > 1000) onReturn();
  hiddenAt = 0;
});
// Restored from the browser's page cache: no visibilitychange on some browsers.
window.addEventListener('pageshow', (e) => { if (e.persisted) onReturn(); });

// The server restarted (a new payload sent) while a scan was on screen: it
// starts with none, so scan the drive again at once and come back to the same
// folder, rather than waiting for a press to find out.
let scanWatching = false;
async function watchScan() {
  if (scanWatching || restorePlace || (S.screen !== 'browse' && S.screen !== 'review')) return;
  scanWatching = true;
  let st;
  try { st = await api('/api/status'); } catch (e) { st = null; }  // still starting
  scanWatching = false;
  if (!st || restorePlace || (S.screen !== 'browse' && S.screen !== 'review')) return;
  if (st.phase === 'idle') scanLost({ status: 404, message: 'no scan' });
  // Another scan already took its place (another device's, maybe after a restart).
  else if (st.phase === 'ready' && st.scan !== S.scanId) {
    await reloadStale('The drive was scanned again since these items were selected. Select them again.');
  }
}
setInterval(watchScan, STORAGE_POLL_MS);

function cancelScan() {
  scanCancelled = true;
  api('/api/cancel', 'POST').catch(() => {});
  toast(t('Scan cancelled'));
}

// ================================================================ menu bar

// The list on screen in the browse tab, with its focus and scroll keys, and
// the folder (`node`) it is a page of, or all of.
function browseList() {
  const ft = fileTab();
  if (ft) return ft;
  if (isGamesTab()) {
    if (S.gnode) return { fk: 'nfocus', sk: 'nscroll', list: S.gnode.children, node: S.gnode };
    if (S.game) return { fk: 'pfocus', sk: 'pscroll', list: S.game.parts };
    return { fk: 'gfocus', sk: 'gscroll', list: S.gameList };
  }
  return { fk: 'focus', sk: 'scroll', list: S.node ? S.node.children : [], node: S.node };
}

// Items Select All can take: not protected locations or other volumes.
// On Clean Up only the safe ones: the ones to check are picked one by one.
function selectable() {
  return browseList().list.filter((x) => (x.kind === 'game' ? gameMarkState(x) !== 'locked' : !isLocked(x)) &&
                                         (S.tab !== 4 || x.safe));
}
function allSelected(list) {
  return list.length > 0 && list.every((x) => (x.kind === 'game' ? gameMarkState(x) === 'all' : isMarked(x)));
}

// Selects every item in the open list; when all already are, unselects them.
// Of a folder shown in pages only the page on screen: the button and the toast
// say so, and what is selected on other pages stays selected.
function selectAll() {
  if (S.clip) {
    toast(S.clipMode === 'move' ? t('Move the waiting items first, or cancel in the Options menu')
                                : t('Paste the waiting items first, or cancel in the Options menu'));
    return;
  }
  const list = selectable(), node = browseList().node;
  if (!list.length) { toast(S.tab === 4 ? t('No safe items: check the others one by one') : t('Nothing here can be selected')); return; }
  // A game row stands for its folders.
  const items = list.flatMap((x) => (x.kind === 'game' ? x.parts.filter((p) => !isLocked(p)) : [x]));
  if (allSelected(list)) {
    for (const x of items) S.marked.delete(x.path);
    toast(items.some(isMarked) ? t('Some items stay selected: a parent folder is selected')
      : paged(node) ? t('Selection cleared on this page') : t('Selection cleared'));
  } else {
    addMarks(items.filter((x) => !isMarked(x)));
    toast(paged(node)
      ? tn(list.length, '{n} item selected on this page only: the folder has {total}', '{n} items selected on this page only: the folder has {total}', { total: fmtCount(node.total) })
      : S.tab === 4 && list.length < S.clean.length
      ? tn(list.length, '{n} safe item selected: check the others one by one', '{n} safe items selected: check the others one by one')
      : tn(list.length, '{n} item selected', '{n} items selected'));
  }
  render();
}

// The menu bar's buttons; Show (a file type) only on Biggest Files, the page
// buttons (`bare`: icons only) only in a folder shown in pages. When the
// bar is wider than the panel (big interface sizes), fitMenuBar() first shows
// the `opt` buttons as icons only, then drops the `pre` of the labels.
// While the open list is empty only Rescan stays (and Show while it picks a
// type, so another can be picked): there is nothing to select, sort or chart.
function menuItems() {
  const empty = !browseList().list.length, pages = paged(browseList().node);
  const items = empty ? [] : [
    { label: () => (allSelected(selectable()) ? (pages ? t('Unselect Page') : t('Unselect All')) : pages ? t('Select Page') : S.tab === 4 ? t('Select All Safe') : t('Select All')), opt: !pages,  // its label says it is one page
      icon: () => (allSelected(selectable()) ? ICON.checked : ICON.box), run: selectAll },
    { pre: () => t('Sort:'), label: () => t(SORT_SHORT[S.sort]), icon: () => ICON.sort, run: chooseSort },
  ];
  if (S.tab === 1 && (!empty || S.btype)) items.push({ pre: () => t('Show:'), label: showLabel, icon: () => ICON.filter, run: chooseFileType });
  items.push({ label: () => t('Rescan'), opt: true, icon: () => ICON.rescan, run: () => refreshScan() });
  if (pages) {
    items.push({ label: () => t('Previous Page'), bare: true, icon: () => ICON.prev, run: () => stepPage(-1) },
               { label: () => t('Next Page'), bare: true, icon: () => ICON.next, run: () => stepPage(1) });
  }
  // Last, so Right from the others reaches it: drawn at the right end of the bar.
  if (!empty) items.push({ corner: true, run: toggleChart });
  return items;
}

// An empty list has no row to focus, so the focus sits on the menu bar
// (S.mauto: put there for that); it goes back to the list once it has rows.
function fitMenuFocus() {
  const empty = !browseList().list.length;
  if (empty && S.mfocus === -1) { S.mfocus = 0; S.mauto = true; }
  else if (!empty && S.mauto) { if (S.mfocus >= 0) S.mfocus = -1; S.mauto = false; }
}

function menuInput(a) {
  const items = menuItems();
  const empty = !browseList().list.length;
  if (a === 'left') S.mfocus = Math.max(0, S.mfocus - 1);
  else if (a === 'right') S.mfocus = Math.min(items.length - 1, S.mfocus + 1);
  else if (a === 'up') { S.mfocus = TABS; S.mauto = false; }
  // Back on an empty list does what it does on the list: up a folder, or leave.
  else if (a === 'back' && empty) { S.mfocus = -1; browseInput(a); return; }
  else if ((a === 'down' || a === 'back') && !empty) S.mfocus = -1;
  else if (a === 'confirm') { items[S.mfocus].run(); return; }
  else return;
  render();
}

// The tab bar, above the menu bar: Left and Right switch tab (no wrapping,
// unlike L1 and R1), Down, Cross and Circle go back to the menu bar or the list.
function tabsInput(a) {
  const tabs = shownTabs(), k = tabs.indexOf(S.tab);
  const empty = !browseList().list.length;
  if (a === 'left' || a === 'right') {
    const to = tabs[k + (a === 'right' ? 1 : -1)];
    if (to == null) return;
    setTab(to); S.hover = null;
  } else if (a === 'down') S.mfocus = 0;
  else if (a === 'confirm' || a === 'back') S.mfocus = empty ? 0 : -1;
  else return;
  render();
}

function menuBar() {
  const items = menuItems();
  fitMenuFocus();
  S.mfocus = Math.min(S.mfocus, items.length - 1);  // Show is gone on another tab
  let corner = '';
  const bar = items.map((m, i) => {
    if (m.corner) { corner = chartSwitch(i); return ''; }
    const btn = `<div class="mbtn${m.opt ? ' opt' : ''}${m.bare ? ' bare' : ''}${S.mfocus === i ? ' focus' : ''}" data-act="mbtn" data-i="${i}"`;
    if (m.bare) return `${btn} title="${esc(m.label())}" aria-label="${esc(m.label())}"><span class="mico">${m.icon()}</span></div>`;
    return `${btn}>
      <span class="mico">${m.icon()}</span><span class="mlab">${m.pre ? `<span class="mpre">${esc(m.pre())} </span>` : ''}${esc(m.label())}</span></div>`;
  }).join('');
  return `<div class="abs menubar${items.some((m) => m.bare) ? ' pages' : ''}">${bar}</div>${corner}`;
}

// At the right end of the menu bar, level with it: the chart shown (Map or
// Rings), as an icon only. Cross or a click shows the other one.
function chartSwitch(i) {
  const rings = S.chart === 'rings';
  const name = esc(rings ? t('Rings') : t('Map'));
  return `<div class="abs mbtn chartsw${S.mfocus === i ? ' focus' : ''}" data-act="mbtn" data-i="${i}" title="${name}" aria-label="${name}">
    <span class="mico">${ICON[rings ? 'rings' : 'map']}</span></div>`;
}

// Keep the menu bar inside its panel, as far from its right edge as from its
// left, and clear of the chart button at its right end.
function fitMenuBar() {
  const bar = $('.menubar'), panel = $('.panel'), sw = $('.chartsw');
  if (!bar || !panel) return;
  const p = panel.getBoundingClientRect();
  let limit = p.right - (bar.getBoundingClientRect().left - p.left);
  if (sw) limit = Math.min(limit, sw.getBoundingClientRect().left - 16 * (p.width / panel.offsetWidth || 1));
  for (const cls of ['fit1', 'fit2']) {
    if (bar.getBoundingClientRect().right <= limit) return;
    bar.classList.add(cls);
  }
}

// ================================================================ actions

function enter(item) {
  if (item.dir && !item.mount) openNode(item.id);
}

function goUp() {
  if (S.node && S.node.parent >= 0) openNode(S.node.parent, S.node.id);
}

function reveal(id, parentId) {
  S.tab = 0;
  S.screen = 'browse';
  openNode(parentId, id);
}

const addMark = (item) => addMarks([item]);
function addMarks(items) {
  // Nothing inside another selected folder stays selected on its own.
  const paths = new Set(items.map((x) => x.path));
  for (const k of [...S.marked.keys()]) if (insideAny(k, paths)) S.marked.delete(k);
  // Remember the folder it lives in, so the review screen can show it.
  const cur = isGamesTab() && S.gnode ? S.gnode : S.node;
  for (const item of items) {
    if (insideAny(item.path, paths)) continue;
    const parentId = item.parentId != null ? item.parentId : cur ? cur.id : S.rootId;
    S.marked.set(item.path, Object.assign({ parentId }, item));
  }
}

// A game row selects (or unselects) all of its folders at once.
function gameMarkState(g) {
  const parts = g.parts.filter((p) => !isLocked(p));
  const n = parts.filter(isMarked).length;
  if (!parts.length) return 'locked';
  return n === parts.length ? 'all' : n || parts.some(hasMarkedInside) ? 'some' : 'none';
}
function toggleGame(g) {
  const st = gameMarkState(g);
  if (st === 'locked') { toast(t(lockReason(g)[1])); return; }
  if (st === 'all') {
    for (const p of g.parts) S.marked.delete(p.path);
    if (g.parts.some(isMarked)) toast(t('Some folders stay selected: a parent folder is selected'));
  } else {
    for (const p of g.parts) if (!isLocked(p) && !isMarked(p)) addMark(p);
  }
  render();
}

// The system partition is only looked at: the server marks all of it protected.
const readOnlyScan = () => !!(S.storage && S.storage.kind === 'system');

function toggleMark(item) {
  if (!item) return;
  if (S.clip && S.screen !== 'review') {
    toast(S.clipMode === 'move' ? t('Move the waiting items first, or cancel in the Options menu')
                                : t('Paste the waiting items first, or cancel in the Options menu'));
    return;
  }
  if (item.kind === 'game') { toggleGame(item); return; }
  if (S.marked.has(item.path)) {
    S.marked.delete(item.path);
  } else if (isLocked(item)) {
    toast(t(lockReason(item)[1]));
    return;
  } else if (isMarked(item)) {
    toast(t('Already included: a parent folder is selected'));
    return;
  } else {
    addMark(item);
  }
  render();
}

function openGame(g) {
  if (!g) return;
  S.game = g;
  S.gpart = S.gnode = null;
  S.pfocus = S.pscroll = 0;
  S.hover = null;
  render();
}
function closeGame() {
  if (!S.game) return;
  const i = S.gameList.indexOf(S.game);
  ++loadToken;
  S.game = S.gpart = S.gnode = null;
  S.hover = null;
  if (i >= 0) { S.gfocus = i; clampList('gfocus', 'gscroll', S.gameList.length, GVIS); }
  render();
}

// Games tab: browse inside one of a game's folders without leaving the tab.
function openPart(p) {
  if (!p) return;
  if (!p.dir) { toast(t('Press Square to select this file for cleanup')); return; }
  if (p.id == null) { toast(t('On {drive}: scan that storage to browse this folder', { drive: ts(p.volume) })); return; }
  S.gpart = p;
  openGameNode(p.id);
}
async function openGameNode(id, focusId, at) {
  const token = ++loadToken;
  let n;
  try { n = await fetchNode(id, focusId, at); } catch (e) {
    if (token !== loadToken) return;
    if (scanLost(e)) return;
    if (e.status !== 404) toast(t('Could not open folder: {error}', { error: ts(e.message) }));
    if (S.gpart && id !== S.gpart.id) openGameNode(S.gpart.id); else closePart();
    return;
  }
  if (token !== loadToken || !S.gpart) return;
  S.gnode = n;
  S.hover = null;
  S.nfocus = 0;
  if (focusId != null) {
    const i = n.children.findIndex((c) => c.id === focusId);
    if (i >= 0) S.nfocus = i;
  } else if (at) S.nfocus = rowAt(n.children, at, n.offset);
  S.nscroll = at && at.scroll != null ? at.scroll - n.offset : Math.max(0, S.nfocus - (VIS >> 1));
  clampList('nfocus', 'nscroll', n.children.length);
  render();
}
// Up a folder; past the game folder itself, back to the game's folder list.
function gameUp() {
  const n = S.gnode;
  if (!n || n.id === S.gpart.id || n.parent < 0) closePart();
  else openGameNode(n.parent, n.id);
}
function closePart() {
  ++loadToken;
  const i = S.game && S.gpart ? S.game.parts.indexOf(S.gpart) : -1;
  S.gpart = S.gnode = null;
  S.hover = null;
  if (i >= 0) { S.pfocus = i; clampList('pfocus', 'pscroll', S.game.parts.length, PVIS); }
  render();
}

function openReview() {
  if (!S.marked.size) { toast(t('Nothing selected yet: press Square on an item')); return; }
  S.screen = 'review';
  S.rfocus = S.rscroll = 0;
  S.rbtn = -1;
  render();
}

function askDelete() {
  const list = markedList();
  if (!list.length) return;
  const scanId = S.scanId;  // the scan the list is from, whatever is open when it is confirmed
  // Every distinct warning: an uninstall through the console must not hide
  // behind another item's note.
  // A game being uninstalled takes its update, add-ons and home screen info
  // with it: their own warnings (about deleting only part of a game) are moot.
  let files = 0;
  const gone = new Set(list.map((m) => m.uninstall).filter(Boolean));
  const warns = [];
  for (const m of list) {
    files += m.files;
    const moot = !m.uninstall && m.removedWith && gone.has(m.removedWith);
    if (m.warn && !moot && !warns.includes(m.warn)) warns.push(m.warn);
  }
  if (list.some((m) => m.save)) warns.unshift(N_('Game saves are selected: they will be deleted for good.'));
  showDialog({
    title: tn(list.length, 'Delete {n} item?', 'Delete {n} items?'),
    lines: [tn(files, '{size} in {n} file will be permanently deleted.', '{size} in {n} files will be permanently deleted.', { size: fmtSize(markedBytes()) }),
            t('This cannot be undone.')],
    // The payload's warnings and this page's one, each in the language shown.
    warning: warns.slice(0, 3).map((w) => (w === 'Game saves are selected: they will be deleted for good.' ? t(w) : ts(w))).join('\n'),
    buttons: [t('Cancel'), t('Hold to Delete')],
    cancel: 0, hold: 1, focus: 1, danger: true,
    onChoose: (i) => { if (i === 1) runDelete(list, scanId); },
  });
}

async function runDelete(list, scanId) {
  // Scanned items go by id; game folders on other volumes by path.
  const ids = list.filter((m) => typeof m.id === 'number').map((m) => m.id);
  const paths = list.filter((m) => typeof m.id !== 'number').map((m) => m.path);
  const body = 'scan=' + encodeURIComponent(scanId) + '&ids=' + ids.join(',') + '&paths=' + encodeURIComponent(paths.join('\n'));
  // The progress screen first: a press while the request is out must not act
  // on the list being deleted (Cross on the review list opens Folders).
  const back = S.screen;
  S.screen = 'deleting';
  // The result counts against what was selected: the payload skips protected
  // and vanished picks without a result of their own.
  S.delSelected = list.length;
  S.scan = { index: 0, total: list.length, freed: 0, goal: markedBytes(), current: '' };
  render();
  await keepPlace(list);
  const seq = await resultSeq();
  let failed = null;
  try { await api('/api/delete', 'POST', body); } catch (e) {
    if (e.status) {
      S.screen = back;
      render();
      if (e.data && e.data.stale) return reloadStale(e.message);
      toast(t('Delete failed to start: {error}', { error: ts(e.message) }));
      return;
    }
    failed = e;  // no reply: the delete may have started all the same
  }
  pollDelete(seq, back, failed);
}

// seq: the server's result count before the delete started. back, failed: the
// screen to go back to and the request's error when its reply was lost.
async function pollDelete(seq, back, failed) {
  const st = await waitChange('deleting', 'delete', seq);
  if (!st) return;
  if (st === 'unstarted') {
    S.screen = back || 'home';
    render();
    toast(t('Delete failed to start: {error}', { error: ts(failed ? failed.message : '') }));
    return;
  }
  if (st === 'lost') {
    return changeLost(t('Cleanup stopped'),
                      t('Disk Space Analyzer restarted before the cleanup finished. Some items may already be deleted: scan again to see what is left.'));
  }
  const r = st.result;
  S.marked.clear();
  await reloadAfterChange(st);
  // Resumed after a reload, the selection is gone: the payload's count is all there is.
  const selected = Math.max(S.delSelected || 0, r.total);
  S.delSelected = 0;
  const skipped = selected - r.total;
  // Every distinct problem is named, up to three in the payload's words, then how many more.
  const notes = [...new Set(r.notes || [])];
  const warns = notes.slice(0, 3).map(ts);
  if (notes.length > 3) warns.push(tn(notes.length - 3, 'And {n} more problem.', 'And {n} more problems.'));
  if (r.errors) warns.push(tn(r.errors, '{n} entry could not be deleted (in use or read-only).', '{n} entries could not be deleted (in use or read-only).'));
  if (skipped > 0) warns.push(tn(skipped, '{n} selected item was skipped: it is protected or no longer there.', '{n} selected items were skipped: they are protected or no longer there.'));
  showDialog({
    title: warns.length ? t('Cleanup finished with problems') : t('Cleanup complete'),
    lines: [t('Freed {size}.', { size: fmtSize(r.freed) }),
            tn(selected, '{removed} of {n} selected item removed.', '{removed} of {n} selected items removed.', { removed: fmtCount(r.removed) })].concat(
      r.savesKept ? [tn(r.savesKept, '{n} game save folder was kept: saves are protected (Settings, Protect Game Saves).',
                        '{n} game save folders were kept: saves are protected (Settings, Protect Game Saves).')] : []),
    warning: warns.join('\n'),  // one per line
    buttons: [t('OK')],
  });
}

// ---------------------------------------------------------------- move

const clipBytes = () => (S.clip || []).reduce((t, m) => t + m.size, 0);

// Keep the selection to move into a folder picked afterwards.
function cutSelection() {
  const list = markedList();
  if (!list.length) return;
  S.clip = list;
  S.clipFrom = S.storage ? { path: S.storage.path, name: S.storage.name } : null;
  S.clipMode = 'cut';
  S.marked.clear();
  S.screen = 'browse';
  if (fileTab()) S.tab = 0;
  render();
  toast(tn(list.length, 'Cut {n} item: open a folder on any storage, then press Triangle to paste',
                        'Cut {n} items: open a folder on any storage, then press Triangle to paste'));
}

function cancelCut() {
  toast(S.clipMode === 'move' ? t('Move cancelled') : t('Cut cancelled'));
  S.clip = null;
  render();
}

// The folder on screen, when cut items can go there.
function pasteFolder() {
  if (S.tab === 0 && S.node) return S.node;
  if (isGamesTab() && S.gnode) return S.gnode;
  return null;
}

function pasteHere() {
  const n = pasteFolder();
  if (!n) { toast(t('Open a folder in the Folders tab to paste the items there')); return; }
  if (readOnlyScan()) { toast(t('The system partition is read-only: items cannot be moved here')); return; }
  if (n.protected && n.id !== S.rootId) { toast(t('Protected system location: items cannot be moved here')); return; }
  if (isLocked(n)) { toast(t('Game saves are protected: items cannot be moved into a save folder')); return; }
  if (S.clip.some((m) => n.path === m.path || n.path.startsWith(m.path + '/'))) {
    toast(t('A folder cannot be moved into itself'));
    return;
  }
  askMove(S.clip, n.path, nodeName(n), () => { S.clip = null; },
          { paste: true, verb: S.clipMode === 'move' ? 'move' : 'paste', from: S.clipFrom, to: S.storage });
}

// Move the selection to another storage: pick one from the list.
// Move the selection: pick a storage (this one too), then a folder on it;
// Triangle moves the items there. Uses the same waiting list as Cut.
async function askMoveTo() {
  const list = markedList();
  if (!list.length) return;
  await loadStorages();
  const cur = S.storage ? S.storage.path : '';
  const targets = S.storages.filter((s) => s.kind !== 'system')
    .sort((a, b) => (b.path === cur) - (a.path === cur));
  if (!targets.length) return;
  showDialog({
    title: t('Move to'),
    lines: [tn(list.length, 'Choose the storage for the {n} selected item ({size}), then pick a folder on it.',
               'Choose the storage for the {n} selected items ({size}), then pick a folder on it.', { size: fmtSize(markedBytes()) })],
    vertical: true,
    buttons: targets.map((s) => (s.path === cur ? t('{drive} (this storage) · {size} free', { drive: ts(s.name), size: fmtSize(s.free) })
                                                : t('{drive} · {size} free', { drive: ts(s.name), size: fmtSize(s.free) }))).concat([t('Cancel')]),
    cancel: targets.length,
    onChoose: (i) => { if (i < targets.length) pickMoveFolder(list, targets[i]); },
  });
}

function pickMoveFolder(list, target) {
  S.clip = list;
  S.clipFrom = S.storage ? { path: S.storage.path, name: S.storage.name } : null;
  S.clipMode = 'move';
  S.marked.clear();
  if (S.storage && target.path === S.storage.path) {
    S.screen = 'browse';
    S.tab = 0;
    openNode(S.rootId);
  } else {
    startScan(target);
  }
  toast(t('Open the folder to move to, then press Triangle'));
}

// opt.paste: waiting items (sent by path); opt.verb: 'move' or 'paste';
// opt.from / opt.to: source and destination storages.
function askMove(list, dest, destName, onStart, opt) {
  const paste = opt.paste, verb = opt.verb || 'move';
  let files = 0, bytes = 0, warn = '';
  for (const m of list) { files += m.files; bytes += m.size; if (!warn && m.warn) warn = m.warn; }
  const lines = [tn(files, '{size} in {n} file will be moved to {path}.', '{size} in {n} files will be moved to {path}.', { size: fmtSize(bytes), path: dest })];
  const cross = !!(opt.from && opt.to && opt.from.path !== opt.to.path);
  if (cross)
    lines.push(t('Moving to another storage copies the data first, then removes the original. This can take a while.'));
  showDialog({
    title: verb === 'paste' ? tn(list.length, 'Paste {n} item into {folder}?', 'Paste {n} items into {folder}?', { folder: destName })
                            : tn(list.length, 'Move {n} item into {folder}?', 'Move {n} items into {folder}?', { folder: destName }),
    lines, warning: ts(warn),
    buttons: [t('Cancel'), verb === 'paste' ? t('Paste') : t('Move')], cancel: 0, focus: 1,
    onChoose: (i) => { if (i === 1) runMove(list, dest, destName, onStart, cross ? opt.from : null, paste); },
  });
}

// from: the source storage when the move leaves it (to report the space freed).
async function runMove(list, dest, destName, onStart, from, paste) {
  let body = 'dest=' + encodeURIComponent(dest);
  if (paste) {
    // Cut items may come from an earlier scan, maybe of another storage: by path.
    body += '&srcs=' + encodeURIComponent(list.map((m) => m.path).join('\n')) + '&sizes=' + list.map((m) => m.size).join(',');
  } else {
    const ids = list.filter((m) => typeof m.id === 'number').map((m) => m.id);
    const paths = list.filter((m) => typeof m.id !== 'number').map((m) => m.path);
    body += '&scan=' + encodeURIComponent(S.scanId) + '&ids=' + ids.join(',') + '&paths=' + encodeURIComponent(paths.join('\n'));
  }
  // Only a move to another storage frees space on the source.
  const src = from && S.storages.find((x) => x.path === from.path);
  S.moveFrom = src ? { path: src.path, name: ts(src.name), free: src.free } : null;
  S.moveTo = destName;
  const back = S.screen;  // the progress screen first, as for a delete
  S.screen = 'moving';
  S.scan = { index: 0, total: list.length, moved: 0, goal: list.reduce((t, m) => t + m.size, 0), current: '', dest };
  render();
  await keepPlace(list);
  const seq = await resultSeq();
  let failed = null;
  try { await api('/api/move', 'POST', body); } catch (e) {
    if (e.status) {
      S.screen = back;
      render();
      if (e.data && e.data.stale) return reloadStale(e.message);
      if (e.data && e.data.need) toast(t('Not enough space on {folder}: needs {size}, {free} free', { folder: destName, size: fmtSize(e.data.need), free: fmtSize(e.data.free) }));
      else toast(t('Move failed to start: {error}', { error: ts(e.message) }));
      return;
    }
    failed = e;  // no reply: the move may have started all the same
  }
  pollMove(seq, back, failed, onStart);
}

// As pollDelete; onStart runs once the move is known to have started.
async function pollMove(seq, back, failed, onStart) {
  const st = await waitChange('moving', 'move', seq, onStart);
  if (!st) return;
  if (st === 'unstarted') {
    S.screen = back || 'home';
    render();
    toast(t('Move failed to start: {error}', { error: ts(failed ? failed.message : '') }));
    return;
  }
  if (st === 'lost') {
    return changeLost(t('Move stopped'),
                      t('Disk Space Analyzer restarted before the move finished. Some items may already be moved: scan again to see where they are.'));
  }
  const r = st.result;
  const from = S.moveFrom;
  await reloadAfterChange(st);
  const notes = [...new Set(r.notes || [])];
  const warns = notes.slice(0, 3).map(ts);
  if (notes.length > 3) warns.push(tn(notes.length - 3, 'And {n} more problem.', 'And {n} more problems.'));
  if (r.errors) warns.push(tn(r.errors, '{n} item could not be moved (a file with that name exists there, in use, or read-only).',
                              '{n} items could not be moved (a file with that name exists there, in use, or read-only).'));
  const lines = [S.moveTo ? tn(r.total, '{moved} of {n} item moved to {folder}.', '{moved} of {n} items moved to {folder}.', { moved: fmtCount(r.removed), folder: S.moveTo })
                          : tn(r.total, '{moved} of {n} item moved.', '{moved} of {n} items moved.', { moved: fmtCount(r.removed) })];
  let freed = 0;
  if (from) {
    await loadStorages();
    const now = S.storages.find((x) => x.path === from.path);
    if (now) freed = now.free - from.free;
  }
  if (freed > 0) lines.push(t('Freed {size} on {drive}.', { size: fmtSize(freed), drive: from.name }));
  if (r.cancelled && r.removed < r.total) lines.push(t('The rest is still where it was.'));
  showDialog({
    title: r.cancelled ? t('Move cancelled') : warns.length ? t('Move finished with problems') : t('Move complete'),
    lines,
    // The server's own words first (changed since the scan), then the count.
    warning: warns.join('\n'),  // one per line
    buttons: [t('OK')],
  });
}

// The server counts every delete and move it finishes (result.seq): the count
// before one starts tells its end from an earlier one's. The last one this page
// saw when the server cannot say (it then cannot take the request either).
async function resultSeq() {
  try { return (await api('/api/status')).result.seq; } catch (e) { return S.resultSeq; }
}

// Shows the progress of the delete or move (phase 'deleting' or 'moving') that
// started after result `seq`, until it ends. Returns the status once it has
// finished, 'unstarted' when the server never took it (ready, same count, as a
// request lost on the way does), 'lost' when the payload restarted meanwhile
// (the count went back, the scan is gone), or null when the payload stops
// answering (the offline screen takes over) or asks for the password.
// onStart: run once the change is seen to have started.
async function waitChange(phase, kind, seq, onStart) {
  const wait = (ms) => new Promise((r) => setTimeout(r, ms));
  for (let fails = 0; ;) {
    let st;
    try { st = await api('/api/status'); } catch (e) {
      if (e.status === 401) return null;
      if (++fails >= 5 && !(await reachServer())) return null;
      await wait(1000);
      continue;
    }
    fails = 0;
    const done = st.root != null && st.result.seq > seq;
    if (onStart && (st.phase === phase || done)) { onStart(); onStart = null; }
    if (st.phase === phase) {
      S.scan = st;
      refreshProgress(kind);
      await wait(300);
      continue;
    }
    if (done) return st;
    return st.phase === 'ready' && st.root != null && st.result.seq === seq ? 'unstarted' : 'lost';
  }
}

// The payload restarted during a delete or move: its scan is gone, and how much
// was done is not known. Home, saying so.
async function changeLost(title, line) {
  keptPlace = null;
  S.marked.clear();
  S.screen = 'home';
  await forgetScan();
  await loadStorages();
  render();
  showDialog({ title, lines: [line], buttons: [t('OK')] });
}

// Stops the move after the item being copied: its partial copy is removed, and
// it and the items after it stay where they are. The result dialog follows.
function cancelMove() {
  if (!S.scan || S.scan.cancelling) return;
  api('/api/move/cancel', 'POST').catch(() => {});
  S.scan = { ...S.scan, cancelling: true };
  render();
}

// Where the user is as a delete or move starts: the open folders and the row
// in each list. Taken before the change, while the selected items are listed.
let keptPlace = null;
async function keepPlace(list) {
  const row = (fk, sk, item, n) => ({ name: item ? item.name : '', index: S[fk] + (n ? n.offset : 0), scroll: S[sk] + (n ? n.offset : 0) });
  const b = S.biggest[S.bfocus];
  const k = {
    path: S.node ? S.node.path : '', row: row('focus', 'scroll', S.node && S.node.children[S.focus], S.node),
    brow: { name: b ? b.path : '', index: S.bfocus, scroll: S.bscroll },
    crow: { name: S.clean[S.cfocus] ? S.clean[S.cfocus].path : '', index: S.cfocus, scroll: S.cscroll },
    gpath: S.gnode ? S.gnode.path : '', grow: row('nfocus', 'nscroll', S.gnode && S.gnode.children[S.nfocus], S.gnode),
    up: {},  // folder path: the row there of the selected item an open folder is in
  };
  for (const p of [k.path, k.gpath]) {
    const m = p && list.find((x) => p === x.path || p.startsWith(x.path + '/'));
    if (!m || m.parentId == null || m.parentId < 0) continue;
    try {
      const n = await fetchNode(m.parentId, m.id);
      k.up[n.path] = { index: n.offset + Math.max(0, n.children.findIndex((c) => c.path === m.path)) };
    } catch (e) { /* its folder's first row then */ }
  }
  keptPlace = k;
}

// Open the folder at `path` below `fromId`, at its row; when the change took the
// folder away, the nearest folder above it that is left, at the gone one's row.
async function reopenAt(fromId, path, at, up, open) {
  let from;
  try { from = await api('/api/node?id=' + fromId); } catch (e) { return open(fromId); }
  const n = await walkTo(from, path, true);
  return open(n.id, null, n.path === path ? at : up[n.path] || { index: 0 });
}

// Files changed on disk: fetch the folder, biggest files and games again, and
// stay where the user was.
async function reloadAfterChange(st) {
  const k = keptPlace;
  keptPlace = null;
  S.storage = st.storage;
  S.resultSeq = st.result.seq;
  S.screen = 'browse';
  S.rootNode = null;
  if (k) { S.cfocus = k.crow.index; S.cscroll = k.crow.scroll; }  // the next row, once the done ones are gone
  loadGames();
  loadCleanup();
  await loadBiggest();
  if (k) {
    S.bfocus = rowAt(S.biggest.map((x) => ({ name: x.path })), k.brow);
    S.bscroll = k.brow.scroll;
    clampList('bfocus', 'bscroll', S.biggest.length, BVIS);
  }
  if (k && k.path) await reopenAt(S.rootId, k.path, k.row, k.up, openNode);
  else await openNode(S.node ? S.node.id : S.rootId, null);
  // The game folder keeps its id; it is gone when the games count drops it.
  if (k && k.gpath && S.gpart) await reopenAt(S.gpart.id, k.gpath, k.grow, k.up, openGameNode);
  else if (S.gnode) openGameNode(S.gnode.id);
}

// The drive was scanned again since this page listed it (by another device, or
// after a restart): the ids on screen name other files now. Drop the selection
// and show the new scan at the same place. Cut items stay: they go by path.
async function reloadStale(message) {
  if (S.marked.size) toast(ts(message));
  S.marked.clear();
  dialogs.dismiss();
  let st;
  try { st = await api('/api/status'); } catch (e) { st = null; }
  if (st && st.phase === 'ready' && st.storage) await enterBrowse(st, currentPlace());
  else { S.screen = 'home'; await loadStorages(); }
  render();
}

// ---------------------------------------------------------------- report

// The PS5 browser cannot download files (ON_PS5): it saves the report on a drive.
// Choose what the report covers: one drive or all of them. `path`: the drive
// focused first. The one scanned already goes in without a new scan.
async function openExport(path) {
  await loadStorages();
  if (!S.storages.length) { toast(t('No storage found')); return; }
  let ready = null;
  try {
    const st = await api('/api/status');
    if (st.phase === 'ready' && st.storage) ready = st.storage.path;
  } catch (e) { /* every drive is scanned then */ }
  const all = S.storages.filter((s) => s.kind !== 'system');
  const items = [];
  if (all.length > 1) items.push([t('All drives ({drives})', { drives: all.map((s) => ts(s.name)).join(', ') }), 'all=1']);
  for (const s of S.storages) {
    const vars = { drive: ts(s.name), size: fmtSize(s.total - s.free) };
    items.push([s.path === ready ? t('{drive} · {size} used · scanned', vars) : t('{drive} · {size} used', vars),
                'paths=' + encodeURIComponent(s.path)]);
  }
  const focus = Math.max(0, items.findIndex((x) => x[1] === 'paths=' + encodeURIComponent(path)));
  items.push([t('Cancel'), null]);
  showDialog({
    title: t('Export Report'),
    lines: [t('Choose what the report covers. The drives are scanned first; a full drive takes a few minutes.')],
    vertical: true,
    buttons: items.map((x) => x[0]),
    cancel: items.length - 1, focus,
    onChoose: (i) => { if (items[i][1]) startReport(items[i][1]); },
  });
}

async function startReport(body) {
  let st;
  // The report is written in the language shown.
  try { st = await api('/api/report/start', 'POST', body + '&lang=' + encodeURIComponent(LANG)); } catch (e) {
    toast(e.status === 409 ? t('Busy: wait for the scan, cleanup or move to finish') : t('Could not start the report: {error}', { error: ts(e.message) }));
    return;
  }
  S.reportBack = S.screen === 'browse' || S.screen === 'review' ? S.screen : 'home';
  S.screen = 'reporting';
  S.scan = st;
  render();
  pollReport();
}

async function pollReport() {
  let st;
  try { st = await api('/api/report/status'); } catch (e) { setTimeout(pollReport, 1000); return; }
  if (S.screen !== 'reporting') return;
  if (st.state === 'scanning' || st.state === 'games') {
    S.scan = st;
    refreshProgress('report');
    setTimeout(pollReport, 400);
    return;
  }
  S.screen = S.reportBack;
  if (S.screen === 'home') await loadStorages();
  render();
  if (st.state === 'ready') showExport(st);
}

function cancelReport() {
  api('/api/report/cancel', 'POST').catch(() => {});
  S.screen = S.reportBack;
  render();
  toast(t('Report cancelled'));
}

// Where the finished report goes.
async function showExport(st) {
  let targets = [];
  try { targets = await api('/api/report/targets'); } catch (e) { /* download only */ }
  const drives = st.drives.map(ts);
  const what = drives.length > 1 ? tn(drives.length, '{n} drive ({drives})', '{n} drives ({drives})', { drives: drives.join(', ') }) : drives[0];
  const items = [];
  if (!ON_PS5) items.push([t('Download to This Device'), downloadReport]);
  for (const tg of targets) items.push([t('Save to {drive}', { drive: ts(tg.name) }), () => saveReport(tg)]);
  if (!items.length) { toast(t('Plug in a USB drive to save the report')); return; }
  items.push([t('Close'), null]);
  showDialog({
    title: t('Report ready'),
    lines: [t('One HTML file ({size}) with every folder and file on {drives} and the space each one takes.', { size: fmtSize(st.size), drives: what }),
            t('It opens in any web browser, so you can keep it or send it to someone.')],
    vertical: true,
    buttons: items.map((x) => x[0]),
    cancel: items.length - 1,
    onChoose: (i) => { if (items[i][1]) items[i][1](); },
  });
}

function downloadReport() {
  // An attachment: the browser saves it and this page stays.
  window.location.href = '/api/report?download=1';
  toast(t('Preparing the report…'));
}

async function saveReport(tg) {
  toast(t('Saving the report to {drive}…', { drive: ts(tg.name) }));
  let r;
  try { r = await api('/api/report/save', 'POST', 'dest=' + encodeURIComponent(tg.path)); } catch (e) {
    toast(t('Could not save the report: {error}', { error: ts(e.message) }));
    return;
  }
  $('#toast').classList.remove('show');
  showDialog({
    title: t('Report saved'),
    lines: [t('{path} ({size})', { path: r.path, size: fmtSize(r.size) }),
            tg.kind === 'usb' ? t('Plug the USB drive into a computer to open the file or share it.')
                              : t('Copy it to a computer (for example over FTP) to open it or share it.')],
    buttons: [t('OK')],
  });
  if (S.screen === 'home') loadStorages().then(render);
}

function openMenu() {
  const items = [[t('Refresh (Rescan {drive})', { drive: S.storage ? ts(S.storage.name) : '' }), () => refreshScan()],
                 [t('Export Report'), () => openExport(S.storage ? S.storage.path : '')]];
  if (S.clip) {
    const n = S.clip.length;
    const move = S.clipMode === 'move';
    items.push([move ? tn(n, 'Move {n} Item Here', 'Move {n} Items Here') : tn(n, 'Paste {n} Item Here', 'Paste {n} Items Here'), pasteHere],
               [move ? tn(n, 'Cancel Move ({n} Item)', 'Cancel Move ({n} Items)') : tn(n, 'Cancel Cut ({n} Item)', 'Cancel Cut ({n} Items)'), cancelCut]);
  } else if (S.marked.size) {
    items.push([tn(S.marked.size, 'Cut {n} Selected', 'Cut {n} Selected'), cutSelection],
               [t('Move Selected To…'), askMoveTo],
               [t('Clear Selection'), clearSelection]);
  }
  items.push([t('Choose Another Storage'), leaveScan], [t('Settings'), openSettings], [t('About'), openAbout],
             [t('Stop Disk Space Analyzer'), stopPayload], [t('Close'), null]);
  showDialog({
    title: t('Menu'),
    vertical: true,
    buttons: items.map((x) => x[0]),
    cancel: items.length - 1,
    onChoose: (i) => { if (items[i][1]) items[i][1](); },
  });
}

// A choice from a list, the current one focused.
// A choice from a list, the current one focused. `again`: a key that is
// picked even when it is the current one (it asks for more). `values`: the
// text shown for each key, already in the language shown.
function choose(title, values, current, onPick, again) {
  const keys = Object.keys(values);
  showDialog({
    title, vertical: true, narrow: true,
    buttons: keys.map((k) => values[k]).concat(t('Close')),
    focus: Math.max(0, keys.indexOf(current)), current: keys.indexOf(current), cancel: keys.length,
    onChoose: (i) => { if (i < keys.length && (keys[i] !== current || keys[i] === again)) onPick(keys[i]); },
  });
}

// Beside the lists: the map (boxes sized by space) or the rings. Kept in settings.json.
function toggleChart() {
  S.chart = S.chart === 'rings' ? 'map' : 'rings';
  S.hover = null;
  saveSetting('chart', S.chart).catch(() => { /* this visit only */ });
  render();
}

function chooseSort() {
  const values = {};
  for (const k of Object.keys(SORTS)) values[k] = t(SORTS[k]);
  choose(t('Sort by'), values, S.sort, (v) => {
    S.sort = v;
    // Each list keeps its focused item focused.
    const resort = (list, focus, scroll, vis = VIS) => {
      const f = list[S[focus]];
      sortItems(list);
      if (f) S[focus] = list.indexOf(f);
      clampList(focus, scroll, list.length, vis);
    };
    // One page of a folder: the server sorts, once it is on screen (resortPage).
    if (S.node && !paged(S.node)) resort(S.node.children, 'focus', 'scroll');
    if (S.gnode && !paged(S.gnode)) resort(S.gnode.children, 'nfocus', 'nscroll');
    resort(S.biggest, 'bfocus', 'bscroll', BVIS);
    resort(S.gameList, 'gfocus', 'gscroll', GVIS);
    for (const s of Object.values(S.gsaved)) if (s.gnode && !paged(s.gnode)) sortItems(s.gnode.children);
    saveSetting('sort', v).catch(() => { /* this visit only */ });
    render();
  });
}

// Biggest Files can show one type of file (web/app.js fileKind(), the
// payload's FileTypeOf()); saves are the files in save folders, the ones
// Protect Game Saves keeps.
// Packages: .pkg and downloads. Disk Images: .exfat, .ffpkg, .ffpfs, .ffpfsc,
// .iso, .img. Videos: captures (.webm, .mp4) and other video files. Custom:
// files whose name holds what was typed (S.bquery), ignoring case.
// English, translated where shown: t(FILE_TYPES[k]).
const FILE_TYPES = { '': N_('All Files'), pkg: N_('Packages'), disk: N_('Disk Images'), video: N_('Videos'), save: N_('Saves'), name: N_('Custom…') };
const quoted = (q) => t('“{text}”', { text: q });
const showLabel = () => (S.btype === 'name' ? quoted(S.bquery) : t(FILE_TYPES[S.btype]));
// Biggest Files' panel meta: "Top 12 videos on this storage", with the type shown.
function topMeta(n) {
  const v = { name: quoted(S.bquery) };
  switch (S.btype) {
    case 'pkg': return tn(n, 'Top {n} package on this storage', 'Top {n} packages on this storage');
    case 'disk': return tn(n, 'Top {n} disk image on this storage', 'Top {n} disk images on this storage');
    case 'video': return tn(n, 'Top {n} video on this storage', 'Top {n} videos on this storage');
    case 'save': return tn(n, 'Top {n} save on this storage', 'Top {n} saves on this storage');
    case 'name': return tn(n, 'Top {n} file named {name} on this storage', 'Top {n} files named {name} on this storage', v);
    default: return tn(n, 'Top {n} on this storage', 'Top {n} on this storage');
  }
}
// ... and its empty list.
function noneMeta() {
  switch (S.btype) {
    case 'pkg': return t('No packages');
    case 'disk': return t('No disk images');
    case 'video': return t('No videos');
    case 'save': return t('No saves');
    case 'name': return t('No files named {name}', { name: quoted(S.bquery) });
    default: return t('No files');
  }
}

function chooseFileType() {
  const values = {};
  for (const k of Object.keys(FILE_TYPES)) values[k] = t(FILE_TYPES[k]);
  if (S.btype === 'name') values.name = t('Custom: {name}', { name: quoted(S.bquery) });
  choose(t('Show'), values, S.btype, async (type) => {
    if (type === 'name') { askFileName(); return; }
    S.btype = type;
    await loadBiggest();
    render();
  }, 'name');
}

// Show only the files whose name holds some text: an extension, a word.
function askFileName() {
  showDialog({
    title: t('Show files named'),
    lines: [t('Part of a file name or an extension, such as .log or backup.')],
    // lower: shown lowercase, since the console's keyboard starts with a
    // capital whatever the field asks (names match in any case). The field
    // is type="url" so that keyboards start in lowercase.
    input: { value: S.btype === 'name' ? S.bquery : '', placeholder: t('Name or extension'), lower: true },
    buttons: [t('Cancel'), t('Show')], cancel: 0, focus: -1,
    onChoose: async (i, d) => {
      const q = d.input.value.trim().toLowerCase().replace(/^\*+/, '');  // "*.log" means ".log"
      if (i !== 1) return;
      if (!q) { if (S.btype === 'name') { S.btype = ''; S.bquery = ''; await loadBiggest(); render(); } return; }
      S.btype = 'name';
      S.bquery = q;
      await loadBiggest();
      render();
    },
  });
}

function openHomeMenu() {
  const items = [];
  if (updateReady()) items.push([t('Update to v{version}', { version: S.update.latest }), askUpdate]);
  items.push([t('Refresh Storage List'), () => loadStorages().then(() => { render(); toast(t('Storage list refreshed')); })]);
  const f = S.storages[S.hfocus];
  items.push([t('Export Report'), () => openExport(f ? f.path : '')]);
  if (S.clip) {
    const n = S.clip.length;
    items.push([S.clipMode === 'move' ? tn(n, 'Cancel Move ({n} Item)', 'Cancel Move ({n} Items)') : tn(n, 'Cancel Cut ({n} Item)', 'Cancel Cut ({n} Items)'), cancelCut]);
  }
  items.push([t('Settings'), openSettings], [t('About'), openAbout], [t('Close'), null]);
  showDialog({
    title: t('Menu'),
    vertical: true,
    buttons: items.map((x) => x[0]),
    cancel: items.length - 1,
    onChoose: (i) => { if (items[i][1]) items[i][1](); },
  });
}

// Home holds no scan: drop it on the server too, or reopening the app (or
// coming back to it) would resume it.
async function forgetScan() {
  ++loadToken;  // folders still loading belong to the scan being dropped
  try { localStorage.removeItem(PLACE_KEY); } catch (e) { /* no storage */ }
  try { await api('/api/forget', 'POST'); } catch (e) { /* server gone: nothing to resume either */ }
}

function leaveScan() {
  // Cut items stay: they can be pasted on another storage.
  const go = async () => { S.screen = 'home'; S.marked.clear(); await forgetScan(); await loadStorages(); render(); };
  const n = S.marked.size;
  if (!n) { go(); return; }
  showDialog({
    title: t('Leave this scan?'),
    lines: [t('You will return to the storage list.'), tn(n, 'Your selection of {n} item will be cleared.', 'Your selection of {n} items will be cleared.')],
    buttons: [t('Stay'), t('Leave')], cancel: 0,
    onChoose: (i) => { if (i === 1) go(); },
  });
}

function stopPayload() {
  showDialog({
    title: t('Stop Disk Space Analyzer?'),
    lines: [t('The background payload stops. Send disk-space-analyzer.elf again to use the app.')],
    buttons: [t('Cancel'), t('Stop')], cancel: 0,
    onChoose: (i) => {
      if (i !== 1) return;
      api('/api/quit', 'POST').catch(() => {});
      document.body.innerHTML = '<p style="font:32px Lato,sans-serif;color:#eaf2ff;text-align:center;margin-top:40vh">' +
        esc(t('Disk Space Analyzer stopped.')) + '</p>';
    },
  });
}

// ================================================================ dialog

// The check before the current choice of a list.
const CHECK = '<svg class="chk" viewBox="0 0 24 24"><path d="M5 12.5l4.5 4.5L19 7.5" fill="none" stroke="currentColor" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/></svg>';

// Every dialog (web/dialog.js): the app's texts, glyphs and redraw.
const dialogs = createDialogs({
  box: () => $('#dialog'),
  render: () => render(),
  esc: (x) => esc(x),
  format: (x) => glyphText(x),
  hint: (g, label, a) => hint(g, label, a),
  pointer: () => S.cursor,
  suppressClicks: (ms) => { clickSuppressUntil = performance.now() + ms; },
  holdMs: HOLD_MS,
  crossGlyph: GLYPH.cross,
  check: CHECK,
  // Read on each draw: the language may change, or load after the start.
  text: () => ({
    type: t('keyboard|Type'), hold: t('Hold to Confirm'), open: t('Open'), choose: t('Choose'), ok: t('OK'),
    select: t('Select'), close: t('Close'), back: t('Back'), move: t('navigate|Move'),
  }),
  noteHtml: (n) => noteHtml(n),
  custom: (d) => d.custom === 'support' ? supportHtml(d) : aboutHtml(d),
  slideState: (root) => slideState(root),
  playSlides: (root, before) => playSlides(root, before),
});
const showDialog = (d) => dialogs.show(d);
const closeDialog = (choice) => dialogs.close(choice);
const typingField = () => dialogs.typingField();

// Settings screen: cards two per row. Focus is a card and one of its controls
// (part): a switch has one, a choice one per value, a stepper two (- and +).
// Left and Right move through the parts, then on to the card beside.
const SET_COLS = 2;
const setParts = (d) => (d.kind === 'choice' ? d.values.length : d.kind === 'stepper' ? 2 : 1);

// The part focused on arriving at a card: the near edge when coming from the
// side, the chosen value (or a stepper's +) when coming from above or below.
function enterPart(i, from) {
  const d = shownSettings()[i];
  if (from === 'left') return 0;
  if (from === 'right') return setParts(d) - 1;
  if (d.kind === 'stepper') return 1;
  return d.kind === 'choice' ? Math.max(0, d.values.indexOf(settings[d.key])) : 0;
}

function settingsInput(a) {
  const list = shownSettings(), rows = settingRows();
  let i = Math.min(S.sfocus, list.length - 1), p = S.spart;
  const r = rows.findIndex((row) => row.includes(i)), col = rows[r].indexOf(i);
  // Up and Down keep the column, onto the one card of a row that has only one.
  const toRow = (row) => { i = row[Math.min(col, row.length - 1)]; p = enterPart(i, 'v'); };
  if (a === 'left') {
    if (p > 0) p--;
    else if (col > 0) { i = rows[r][col - 1]; p = enterPart(i, 'right'); }
  } else if (a === 'right') {
    if (p < setParts(list[i]) - 1) p++;
    else if (col < rows[r].length - 1) { i = rows[r][col + 1]; p = enterPart(i, 'left'); }
  } else if (a === 'up' || a === 'pageup') {
    if (r > 0) toRow(rows[r - 1]);
  } else if (a === 'down' || a === 'pagedown') {
    if (r < rows.length - 1) toRow(rows[r + 1]);
  } else if (a === 'confirm') {
    activateSetting(i, p);
    return;
  } else if (a === 'back') {
    closeSettings();
    return;
  } else {
    return;
  }
  S.sfocus = i;
  S.spart = p;
  S.sreveal = true;
  render();
}

// ================================================================ input dispatch

const REPEATS = new Set(['up', 'down', 'left', 'right', 'pageup', 'pagedown']);
let last = { a: '', src: '', t: 0 };
let lastBack = -1e9;  // when the last Circle that did not come from history arrived

function input(a, src) {
  const now = performance.now();
  if (a === 'back' && src !== 'history') lastBack = now;
  // The same press can arrive as a key event and as a gamepad button.
  // Circle is slower to arrive twice (key, then pad) and a second one would
  // skip a folder or leave the scan: give it longer.
  if (a === last.a && src !== last.src && now - last.t < (a === 'back' ? 250 : 90)) return;
  last = { a, src, t: now };
  if (['up', 'down', 'left', 'right', 'pageup', 'pagedown'].includes(a)) { S.cursor = false; S.hover = null; }

  if (S.dialog) { dialogs.input(a); return; }
  switch (S.screen) {
    case 'home': homeInput(a); break;
    case 'scanning': if (a === 'back') cancelScan(); break;
    case 'reporting': if (a === 'back') cancelReport(); break;
    case 'moving': if (a === 'back') cancelMove(); break;
    case 'browse': browseInput(a); break;
    case 'review': reviewInput(a); break;
    case 'settings': settingsInput(a); break;
    default: break;
  }
}

// Home focus: a storage card, -3 for the buttons in the top right corner or -2 for the cards in the Other section
// below the storages (S.hbtn picks the button or card in that row).
// Labels in English (HOME_TOOLS is keyed by them), translated where shown.
const HOME_BTNS = {
  '-3': [[N_('verb|Update'), 'update', () => askUpdate(), 'good'], [N_('verb|Update'), 'warn', () => explainUpdatesOff(), 'warn'],
    [N_('Support'), 'heart', openSupport], [N_('Settings'), 'gear', () => openSettings()], [N_('About'), 'info', () => openAbout()],
    [N_('Log Out'), 'logout', () => askLogout(), 'out']],
  '-2': [[N_('Export Report'), 'report', () => openExport(S.storages[0] ? S.storages[0].path : '')]],
};
// The buttons of a row shown now: the green Update when a newer version is
// ready, the yellow one for a copy Payload Manager cannot update (update.js),
// Log Out on another device while a password is set.
const homeRow = (row) => HOME_BTNS[row].filter((b) => (b[3] !== 'good' || updateReady()) && (b[3] !== 'warn' || updatesOff()) &&
  (b[3] !== 'out' || canLogOut()));
const canLogOut = () => !LOCAL && !!(serverInfo && serverInfo.locked);

// This device forgets the password: the cookie goes, and the password prompt shows.
function askLogout() {
  showDialog({
    title: t('Log out?'),
    lines: [t('This device will need the password to open the app again. Other devices stay logged in.')],
    buttons: [t('Cancel'), t('Log Out')], cancel: 0,
    onChoose: async (c) => {
      if (c !== 1) return;
      try {
        await api('/api/logout', 'POST');
        location.reload();
      } catch (e) {
        toast(t('Could not log out: {error}', { error: ts(e.message) }));
      }
    },
  });
}

// Other section: what each card says under its name.
const HOME_TOOLS = { 'Export Report': N_('An HTML file listing every folder and file, to keep or share') };

function homeBtns(row) {
  if (row === -2) {
    return homeRow(row).map((b, i) =>
      `<div class="card tool${S.hfocus === row && S.hbtn === i ? ' focus' : ''}" data-act="hbtn" data-r="${row}" data-i="${i}" role="button">
        <div class="ico">${ICON[b[1]]}</div><div class="name ellipsis">${esc(t(b[0]))}</div>
        <div class="path">${esc(HOME_TOOLS[b[0]] ? t(HOME_TOOLS[b[0]]) : '')}</div></div>`).join('');
  }
  return homeRow(row).map((b, i) =>
    `<div class="home-btn${b[3] ? ` ${b[3]}` : ''}${S.hfocus === row && S.hbtn === i ? ' focus' : ''}" data-act="hbtn" data-r="${row}" data-i="${i}" role="button">${ICON[b[1]]}<span>${esc(t(b[0]))}</span></div>`).join('');
}

// Drives plugged into the console (M.2 slot, USB) rather than its own SSD.
function isExternal(s) {
  return s.kind === 'ext' || s.kind === 'usb' || /^\/mnt\/(ext|usb)\d/.test(s.path);
}

// Home order: internal 0, then M.2 / extended storage 1, then USB drives 2.
function storageRank(s) {
  if (!isExternal(s)) return 0;
  return s.kind === 'ext' || /^\/mnt\/ext\d/.test(s.path) ? 1 : 2;
}

// The storage cards as they sit on screen: rows of up to two card indices,
// internal drives first (S.storages is sorted that way).
function homeRows() {
  const rows = [];
  for (let k = 0; k < S.storages.length; k += 2) rows.push([k, k + 1].filter((i) => i < S.storages.length));
  return rows;
}

function homeInput(a) {
  const n = S.storages.length;
  const rows = homeRows();
  const prev = S.hfocus;
  S.hreveal = true;
  if (S.hfocus <= -2) {
    const btns = homeRow(S.hfocus);
    S.hbtn = Math.min(S.hbtn, btns.length - 1);
    if (a === 'left' && S.hbtn > 0) S.hbtn--;
    else if (a === 'right' && S.hbtn < btns.length - 1) S.hbtn++;
    else if (a === 'down' && S.hfocus === -3) S.hfocus = n ? 0 : -2;
    else if (a === 'up' && S.hfocus === -2) S.hfocus = n ? rows[rows.length - 1][0] : -3;
    else if (a === 'confirm') { btns[S.hbtn][2](); return; }
    else if (a === 'menu') { openHomeMenu(); return; }
  } else if (['up', 'down', 'left', 'right'].includes(a)) {
    const r = rows.findIndex((row) => row.includes(S.hfocus));
    const c = r < 0 ? 0 : rows[r].indexOf(S.hfocus);
    const to = (row) => row[Math.min(c, row.length - 1)];
    if (a === 'up') S.hfocus = r > 0 ? to(rows[r - 1]) : -3;
    else if (a === 'down') S.hfocus = r >= 0 && r < rows.length - 1 ? to(rows[r + 1]) : -2;
    else if (a === 'left' && c > 0) S.hfocus = rows[r][c - 1];
    else if (a === 'right' && r >= 0 && c + 1 < rows[r].length) S.hfocus = rows[r][c + 1];
  } else if (a === 'confirm' && S.storages[S.hfocus]) { startScan(S.storages[S.hfocus]); return; }
  else if (a === 'menu') { openHomeMenu(); return; }
  else if (a === 'review') { openSettings(); return; }
  else if (a === 'mark') { openExport(S.storages[S.hfocus] ? S.storages[S.hfocus].path : ''); return; }
  if (S.hfocus !== prev && S.hfocus <= -2) S.hbtn = 0;
  render();
}

function browseInput(a) {
  if (a === 'tabprev' || a === 'tabnext') {
    const tabs = shownTabs(), n = tabs.length;
    setTab(tabs[(tabs.indexOf(S.tab) + (a === 'tabnext' ? 1 : n - 1)) % n]);
    S.hover = null; render(); return;
  }
  if (a === 'menu') { openMenu(); return; }
  if (a === 'review') { if (S.clip) pasteHere(); else openReview(); return; }
  if (S.mfocus === TABS) { tabsInput(a); return; }
  if (S.mfocus >= 0) { menuInput(a); return; }
  if (a === 'up') {
    const b = browseList();
    if (S[b.fk] <= 0) { S.mfocus = 0; render(); return; }
  }
  if (isGamesTab()) { gamesInput(a); return; }
  const ft = fileTab();
  if (ft) {
    const n = ft.list.length;
    const f = ft.list[S[ft.fk]];
    if (a === 'up') S[ft.fk]--;
    else if (a === 'down') S[ft.fk]++;
    else if (a === 'pageup') S[ft.fk] -= ft.vis;
    else if (a === 'pagedown') S[ft.fk] += ft.vis;
    else if ((a === 'confirm' || a === 'right') && f) { reveal(f.id, f.parentId); return; }
    else if (a === 'mark') { toggleMark(f); return; }
    else if (a === 'back') { leaveScan(); return; }
    else if (a === 'left') return;
    clampList(ft.fk, ft.sk, n, ft.vis);
    render();
    return;
  }
  if (!S.node) return;
  const f = focusedItem();
  const n = S.node.children.length;
  if (a === 'up') S.focus--;
  else if (a === 'down') S.focus++;
  else if (a === 'pageup') S.focus -= VIS;
  else if (a === 'pagedown') S.focus += VIS;
  else if (a === 'confirm' || a === 'right') {
    if (f && f.dir && !f.mount) enter(f);
    else if (f && a === 'confirm') toast(f.mount ? t('Separate volume: scan it from the storage list')
                                                 : t('Press Square to select this file for cleanup'));
    return;
  } else if (a === 'left') { goUp(); return; }
  else if (a === 'back') { if (S.node.parent >= 0) goUp(); else leaveScan(); return; }
  else if (a === 'mark') { toggleMark(f); return; }
  const to = S.node.offset + S.focus;
  clampList('focus', 'scroll', n);
  if (turnPage(to)) return;
  render();
}

function gamesInput(a) {
  if (S.gnode) {
    const n = S.gnode, f = n.children[S.nfocus];
    if (a === 'up') S.nfocus--;
    else if (a === 'down') S.nfocus++;
    else if (a === 'pageup') S.nfocus -= VIS;
    else if (a === 'pagedown') S.nfocus += VIS;
    else if (a === 'confirm' || a === 'right') {
      if (f && f.dir && !f.mount) openGameNode(f.id);
      else if (f && a === 'confirm') toast(f.mount ? t('Separate volume: scan it from the storage list')
                                                   : t('Press Square to select this file for cleanup'));
      return;
    } else if (a === 'left' || a === 'back') { gameUp(); return; }
    else if (a === 'mark') { toggleMark(f); return; }
    const to = n.offset + S.nfocus;
    clampList('nfocus', 'nscroll', n.children.length);
    if (turnPage(to)) return;
    render();
    return;
  }
  const g = S.game;
  const [fk, sk, list] = g ? ['pfocus', 'pscroll', g.parts] : ['gfocus', 'gscroll', S.gameList];
  const vis = g ? PVIS : GVIS;
  const f = list[S[fk]];
  if (a === 'up') S[fk]--;
  else if (a === 'down') S[fk]++;
  else if (a === 'pageup') S[fk] -= vis;
  else if (a === 'pagedown') S[fk] += vis;
  else if (a === 'confirm' || a === 'right') { if (f) { if (g) openPart(f); else openGame(f); } return; }
  else if (a === 'mark') { toggleMark(f); return; }
  else if (a === 'back' || a === 'left') { if (g) closeGame(); else if (a === 'back') leaveScan(); return; }
  clampList(fk, sk, list.length, vis);
  render();
}

function reviewAction(b) {
  if (b === RBTN.cut) cutSelection();
  else if (b === RBTN.move) askMoveTo();
  else if (b === RBTN.clear) clearSelection();
  else askDelete();
}

function clearSelection() {
  S.marked.clear();
  S.screen = 'browse';
  render();
  toast(t('Selection cleared'));
}

// Focus moves from the list to the buttons on the right:
//   [Cut] [Move To] [Clear]
//   [Delete Permanently]
function reviewInput(a) {
  const list = markedList();
  const b = S.rbtn, inList = b < 0;
  if (a === 'up') { if (inList) S.rfocus--; else if (b === RBTN.del) S.rbtn = RBTN.cut; }
  else if (a === 'down') { if (inList) S.rfocus++; else if (b !== RBTN.del) S.rbtn = RBTN.del; }
  else if (a === 'pageup') S.rfocus -= RVIS;
  else if (a === 'pagedown') S.rfocus += RVIS;
  else if (a === 'right') { if (inList) S.rbtn = RBTN.cut; else if (b < RBTN.clear) S.rbtn = b + 1; }
  else if (a === 'left') S.rbtn = b === RBTN.move || b === RBTN.clear ? b - 1 : -1;
  else if (a === 'back') { S.screen = 'browse'; render(); return; }
  else if (a === 'mark' && inList && list[S.rfocus]) {
    toggleMark(list[S.rfocus]);
    if (!S.marked.size) { S.screen = 'browse'; render(); return; }
  } else if (a === 'confirm') {
    if (!inList) reviewAction(b);
    else if (list[S.rfocus]) revealPath(list[S.rfocus]);
    return;
  } else if (a === 'review') { askDelete(); return; }
  clampList('rfocus', 'rscroll', S.marked.size, RVIS);
  render();
}

// Items picked from the list or biggest files carry their parent id.
function revealPath(item) {
  if (item.parentId != null && item.parentId >= 0 && item.id != null) reveal(item.id, item.parentId);
  else if (item.parent != null) reveal(item.id, item.parent);
  else if (item.volume) toast(t('On {drive}: scan that storage to browse this folder', { drive: ts(item.volume) }));
}

// ---------------------------------------------------------------- pointer actions

function act(el) {
  const k = el.dataset.act, i = Number(el.dataset.i);
  switch (k) {
    case 'storage': S.hfocus = i; startScan(S.storages[i]); break;
    case 'hbtn': S.hfocus = Number(el.dataset.r); S.hbtn = i; homeRow(S.hfocus)[i][2](); break;
    case 'tab': setTab(i); S.hover = null; render(); break;
    case 'crumb': S.tab = 0; openNode(i); break;
    case 'check': {
      const item = S.screen === 'review' ? markedList()[i] : fileTab() ? fileTab().list[i]
        : isGamesTab() ? (S.gnode ? S.gnode.children[i] : S.game ? S.game.parts[i] : S.gameList[i]) : S.node.children[i];
      toggleMark(item);
      if (S.screen === 'review' && !S.marked.size) { S.screen = 'browse'; render(); }
      break;
    }
    case 'row':
      if (S.screen === 'review') { S.rfocus = i; S.rbtn = -1; revealPath(markedList()[i]); break; }
      if (fileTab()) { const ft = fileTab(); S[ft.fk] = i; reveal(ft.list[i].id, ft.list[i].parentId); break; }
      if (isGamesTab()) {
        if (S.gnode) {
          const c = S.gnode.children[i];
          S.nfocus = i;
          if (c.dir && !c.mount) openGameNode(c.id); else toggleMark(c);
        } else if (S.game) { S.pfocus = i; const p = S.game.parts[i]; if (p.dir) openPart(p); else toggleMark(p); } else { S.gfocus = i; openGame(S.gameList[i]); }
        break;
      }
      S.focus = i;
      if (S.node.children[i].dir && !S.node.children[i].mount) enter(S.node.children[i]);
      else toggleMark(S.node.children[i]);
      break;
    case 'seg': {
      const s = chart.segs[i];
      if (!s) break;
      if (fileTab()) {
        const ft = fileTab(), j = ft.list.findIndex((c) => c.id === s.id);
        if (j >= 0) { S[ft.fk] = j; reveal(ft.list[j].id, ft.list[j].parentId); }
        break;
      }
      if (isGamesTab()) {
        if (S.gnode) {
          if (s.dir && s.hasKids) openGameNode(s.id);
          else openGameNode(s.chain.length > 1 ? s.chain[s.chain.length - 2] : chart.rootId, s.id);
          break;
        }
        if (S.game) { const p = S.game.parts.find((x) => x.cid === s.id); if (p) openPart(p); break; }
        const g = S.gameList.find((x) => x.cid === s.chain[0]);
        if (g) {
          openGame(g);
          const j = g.parts.findIndex((x) => x.cid === s.id);
          if (j >= 0) { S.pfocus = j; render(); }
        }
        break;
      }
      if (s.dir && s.hasKids) { S.tab = 0; openNode(s.id); }
      else reveal(s.id, s.chain.length > 1 ? s.chain[s.chain.length - 2] : chart.rootId);
      break;
    }
    case 'center': if (S.tab === 0) goUp(); else if (isGamesTab()) { if (S.gnode) gameUp(); else closeGame(); } break;
    case 'gcrumb': closeGame(); break;
    case 'gpcrumb': closePart(); break;
    case 'gncrumb': openGameNode(i); break;
    case 'hint': input(el.dataset.a, 'click'); break;
    case 'rbtn': S.rbtn = i; reviewAction(i); break;
    case 'mbtn': {
      const m = menuItems()[i];
      S.mfocus = i;
      render();
      if (m) m.run();
      break;
    }
    case 'dlg': if (S.dialog && i !== S.dialog.hold) closeDialog(i); break;
    // A switch card flips wherever it is clicked; the other cards act on their buttons.
    case 'scard':
      if (S.sfocus !== i) { S.sfocus = i; S.spart = enterPart(i, 'v'); render(); }
      if (shownSettings()[i].kind === 'switch') activateSetting(i, 0);
      break;
    case 'spart': S.sfocus = i; S.spart = Number(el.dataset.p); activateSetting(i, S.spart); break;
    default: break;
  }
}

function hover(el) {
  const k = el.dataset.act;
  let i = Number(el.dataset.i);
  let changed = false;
  if (k === 'storage' && S.hfocus !== i) { S.hfocus = i; changed = true; }
  if (k === 'hbtn' && (S.hfocus !== Number(el.dataset.r) || S.hbtn !== i)) { S.hfocus = Number(el.dataset.r); S.hbtn = i; changed = true; }
  if ((k === 'row' || k === 'check') && S.screen === 'browse' && S.mfocus !== -1) { S.mfocus = -1; changed = true; }
  if (k === 'mbtn' && S.mfocus !== i) { S.mfocus = i; changed = true; }
  if (k === 'row' || k === 'check') {
    if (S.screen === 'review') { if (S.rfocus !== i || S.rbtn >= 0) { S.rfocus = i; S.rbtn = -1; changed = true; } }
    else if (fileTab()) { const fk = fileTab().fk; if (S[fk] !== i) { S[fk] = i; changed = true; } }
    else if (isGamesTab()) {
      const fk = S.gnode ? 'nfocus' : S.game ? 'pfocus' : 'gfocus';
      if (S[fk] !== i) { S[fk] = i; changed = true; }
    } else if (S.focus !== i) { S.focus = i; changed = true; }
  }
  if (k === 'rbtn' && S.rbtn !== i) { S.rbtn = i; changed = true; }
  if (k === 'dlg' && dialogs.focus(i)) changed = true;
  if (k === 'scard' && S.sfocus !== i) { S.sfocus = i; S.spart = enterPart(i, 'v'); changed = true; }
  if (k === 'spart' && (S.sfocus !== i || S.spart !== Number(el.dataset.p))) {
    S.sfocus = i; S.spart = Number(el.dataset.p); changed = true;
  }
  if (k === 'seg') {
    const s = chart.segs[i];
    if (S.hover !== s) {
      S.hover = s;
      // A segment selects its list item (or the list item it lives in) and scrolls to it,
      // taking focus from the menu bar (say, after a click on the chart button) so the row shows it.
      if (s && S.screen === 'browse') S.mfocus = -1;
      if (s && S.tab === 0 && S.node) {
        const j = S.node.children.findIndex((c) => c.id === s.chain[0]);
        if (j >= 0) { S.focus = j; clampList('focus', 'scroll', S.node.children.length); }
      } else if (s && fileTab()) {
        const ft = fileTab(), j = ft.list.findIndex((c) => c.id === s.id);
        if (j >= 0) { S[ft.fk] = j; clampList(ft.fk, ft.sk, ft.list.length, ft.vis); }
      } else if (s && isGamesTab() && S.gnode) {
        const j = S.gnode.children.findIndex((c) => c.id === s.chain[0]);
        if (j >= 0) { S.nfocus = j; clampList('nfocus', 'nscroll', S.gnode.children.length); }
      } else if (s && isGamesTab()) {
        const [fk, sk, list] = S.game ? ['pfocus', 'pscroll', S.game.parts] : ['gfocus', 'gscroll', S.gameList];
        const j = list.findIndex((c) => c.cid === s.chain[0]);
        if (j >= 0) { S[fk] = j; clampList(fk, sk, list.length, S.game ? PVIS : GVIS); }
      }
      changed = true;
    }
  } else if (S.hover && k !== 'center') { S.hover = null; changed = true; }
  if (changed) render();
}

// ---------------------------------------------------------------- DOM events

const KEYS = {
  ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right', Enter: 'confirm',
  ' ': 'mark', Escape: 'back', Backspace: 'back', Tab: 'review', Delete: 'review',
  q: 'tabprev', e: 'tabnext', PageUp: 'pageup', PageDown: 'pagedown', m: 'menu', ContextMenu: 'menu',
  F1: 'review', F2: 'mark', F5: 'tabprev', F6: 'tabnext', F7: 'pageup', F8: 'pagedown',
};
const KEYCODES = { 38: 'up', 40: 'down', 37: 'left', 39: 'right', 13: 'confirm', 27: 'back', 8: 'back',
                   32: 'mark', 9: 'review', 33: 'pageup', 34: 'pagedown',
                   112: 'review', 113: 'mark', 116: 'tabprev', 117: 'tabnext', 118: 'pageup', 119: 'pagedown' };
// Buttons the browser also gives a default action (history back, reload).
const BROWSER_KEYS = new Set([112, 113, 116, 117, 118, 119]);
let lastFnKey = 0;

// A held button repeats its keydown every 50 ms, without e.repeat on the PS5.
let heldKey = 0, heldAt = 0;

document.addEventListener('keydown', (e) => {
  // Typing in a dialog's text field: keys type, but for Enter (choose the
  // last button, Show), Esc and Down (leave the field).
  const field = typingField();
  if (field) {
    if (e.key === 'Enter' || e.keyCode === 13) { e.preventDefault(); field.blur(); closeDialog(S.dialog.shown - 1); }
    else if (e.key === 'Escape' || e.keyCode === 27 || e.key === 'ArrowDown') { e.preventDefault(); field.blur(); }
    return;
  }
  const now = performance.now();
  const a = KEYS[e.key] || KEYCODES[e.keyCode];
  const repeat = e.repeat || (e.keyCode === heldKey && now - heldAt < 600);
  heldKey = e.keyCode;
  heldAt = now;
  if (!a) return;
  // Left to the browser, Circle on home finds no page to go back to: the PS5 closes the app.
  if (a === 'back' && homeIdle() && !repeat && !stepping && history.state && history.state.g === 0) return;
  e.preventDefault();
  if (a === 'back' && homeIdle()) return;
  if (BROWSER_KEYS.has(e.keyCode) || /^F\d$/.test(e.key)) lastFnKey = now;
  if (a === 'confirm') dialogs.crossDown('key');
  if (repeat && !REPEATS.has(a)) return;
  input(a, 'key');
});
document.addEventListener('keyup', (e) => {
  if (typingField()) return;
  if (e.keyCode === heldKey) heldKey = 0;
  const a = KEYS[e.key] || KEYCODES[e.keyCode];
  if (!a) return;
  e.preventDefault();
  if (a === 'confirm') dialogs.crossUp('key');
});

let lastPointer = { x: -1, y: -1 };
document.addEventListener('mousemove', (e) => {
  if (e.screenX === lastPointer.x && e.screenY === lastPointer.y) return;  // not a real move
  lastPointer = { x: e.screenX, y: e.screenY };
  S.cursor = true;
  const el = e.target.closest('[data-act]');
  if (el) hover(el);
  else if (S.hover) { S.hover = null; render(); }
});

let clickSuppressUntil = 0;
document.addEventListener('click', (e) => {
  if (performance.now() < clickSuppressUntil) return;
  // A link opens when the pointer clicked it; a Cross press that only lands
  // on it acts on the focused item instead. A script's click (a.click(), a
  // test tool) is no press at all: the link opens.
  if (e.target.closest('a[href]')) { if (S.cursor || !e.isTrusted) return; e.preventDefault(); }
  const el = e.target.closest('[data-act]');
  // D-pad users press Cross wherever the browser's cursor happens to rest:
  // act on the focused item unless the cursor was moved since.
  if (!S.cursor) { input('confirm', 'click'); return; }
  if (el) { act(el); return; }
  // A pointer click that hit nothing clickable never confirms: on a dialog's
  // dark shade it cancels, like Circle; anywhere else it does nothing.
  if (S.dialog && e.target.id === 'dialog') input('back', 'click');
});

// The PS5 browser turns Cross into a mouse press wherever its pointer rests,
// so with the pointer unused a press anywhere holds the focused button.
const pointerDown = (e) => {
  if (e.type === 'mousedown' && e.button !== 0) return;
  dialogs.pointerDown(e.target);
};
const pointerUp = () => dialogs.crossUp('ptr');
document.addEventListener('mousedown', pointerDown);
document.addEventListener('mouseup', pointerUp);
document.addEventListener('touchstart', pointerDown, { passive: true });
document.addEventListener('touchend', pointerUp);
document.addEventListener('touchcancel', pointerUp);

let wheelAcc = 0;
document.addEventListener('wheel', (e) => {
  wheelAcc += e.deltaY;
  while (Math.abs(wheelAcc) >= 60) {
    const a = wheelAcc > 0 ? 'down' : 'up';
    wheelAcc -= Math.sign(wheelAcc) * 60;
    const cur = S.cursor;
    input(a, 'wheel');
    S.cursor = cur;
  }
  e.preventDefault();
}, { passive: false });

// Circle reaches the PS5 browser as Escape, and its default action is "back".
// Off home, keep one spare history entry so a back lands here instead of
// leaving the page. On home there is none: Circle is left to the browser, and
// the PS5 closes the app as it does for other browser apps.
let stepping = false;
const homeIdle = () => (S.screen === 'home' || S.screen === 'offline') && !S.dialog;
function syncHistory() {
  if (stepping) return;
  const spare = history.state && history.state.g === 1;
  if (!homeIdle() && !spare) history.pushState({ g: 1 }, '');
  else if (homeIdle() && spare) { stepping = true; history.back(); }
}
history.replaceState({ g: 0 }, '');
window.addEventListener('popstate', () => {
  const now = performance.now();
  if (stepping) { stepping = false; syncHistory(); return; }
  // A Circle already handled as a pad button, a browser default for L1 and co.,
  // or the popstate WebKit fires on load.
  if (now - lastBack >= 400 && now - lastFnKey >= 600 && now > 1500) input('back', 'history');
  syncHistory();
});

// ---------------------------------------------------------------- gamepad

const PAD = { 0: 'confirm', 1: 'back', 2: 'mark', 3: 'review', 4: 'tabprev', 5: 'tabnext',
              6: 'pageup', 7: 'pagedown', 8: 'menu', 9: 'menu', 12: 'up', 13: 'down', 14: 'left', 15: 'right' };
const padPrev = {}, padNext = {};
let rsAcc = 0, padT = 0;

function pollPad(t) {
  const pads = navigator.getGamepads && !typingField() ? navigator.getGamepads() : [];
  const dt = padT ? Math.min(0.1, (t - padT) / 1000) : 0;
  padT = t;
  for (const p of pads) {
    if (!p || !p.connected) continue;
    p.buttons.forEach((b, i) => {
      const a = PAD[i];
      if (!a) return;
      const down = b.pressed || b.value > 0.5, was = padPrev[i];
      if (down && !was) { padNext[i] = t + 380; padPress(a); }
      else if (down && REPEATS.has(a) && t >= padNext[i]) { padNext[i] = t + 65; input(a, 'pad'); }
      else if (!down && was && a === 'confirm') dialogs.crossUp('pad');
      padPrev[i] = down;
    });
    // Right stick: scroll, faster the further it is pushed.
    const ry = p.axes[3] || 0;
    if (Math.abs(ry) > 0.25) {
      const k = (Math.abs(ry) - 0.25) / 0.75;
      rsAcc += (3 + 27 * k * k) * dt * Math.sign(ry);
      while (rsAcc >= 1) { input('down', 'pad'); rsAcc -= 1; }
      while (rsAcc <= -1) { input('up', 'pad'); rsAcc += 1; }
    } else rsAcc = 0;
    break;
  }
  requestAnimationFrame(pollPad);
}

function padPress(a) {
  if (a === 'confirm') {
    if (S.cursor) return;  // the browser turns Cross into a click under the cursor
    clickSuppressUntil = performance.now() + 300;
    dialogs.crossDown('pad');
  }
  input(a, 'pad');
}
requestAnimationFrame(pollPad);

// ================================================================ chart

const R0 = 135, RING = [100, 82, 64, 48];
const chart = { key: '', el: null, segs: [], colors: new Map(), rootId: -1, hl: null };

function arcPath(r0, r1, a0, a1) {
  const gap = a1 - a0 > 0.02 ? 0.0035 : 0;
  a0 += gap; a1 -= gap; r0 += 1.5;
  if (a1 - a0 > TAU - 0.002) a1 = a0 + TAU - 0.002;
  const pt = (r, a) => (450 + Math.sin(a) * r).toFixed(1) + ',' + (450 - Math.cos(a) * r).toFixed(1);
  const large = a1 - a0 > Math.PI ? 1 : 0;
  return `M${pt(r1, a0)}A${r1},${r1} 0 ${large} 1 ${pt(r1, a1)}L${pt(r0, a1)}A${r0},${r0} 0 ${large} 0 ${pt(r0, a0)}Z`;
}

// Chart colours, shared by the rings and the map (and web/report.html, which
// keeps the same formulas): a top-level item's hue comes from where it starts
// among its siblings (`at`: the share of the root before it), so it keeps its
// colour between the two charts and in the list's bars. Folders are bright and
// get lighter with depth; files are pale. flat: plain files (Biggest Files),
// coloured like folders.
const hueAt = (at) => (30 + 300 * at) % 360;
const segHsl = (h, depth, bright) => (bright ? [h, 92 - depth * 12, 52 + depth * 7] : [h, 30, 82 - depth * 2]);
const hslCss = (c) => `hsl(${c[0].toFixed(0)},${c[1]}%,${c[2]}%)`;
// Dark or white text, whichever reads better on hsl(h, s%, l%).
function inkOn([h, s, l]) {
  s /= 100; l /= 100;
  const f = (n) => { const k = (n + h / 30) % 12; return l - s * Math.min(l, 1 - l) * Math.max(-1, Math.min(k - 3, 9 - k, 1)); };
  const lin = (c) => (c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4));
  const y = 0.2126 * lin(f(0)) + 0.7152 * lin(f(8)) + 0.0722 * lin(f(4));
  return y > 0.18 ? '#0b1a2e' : '#fff';
}

function buildChart(root, flat) {
  const map = S.chart !== 'rings';
  const key = [root.id, root.size, S.resultSeq, root.rings.length, map ? 'map' : 'rings', settings.textSize].join(':');
  if (chart.key === key && chart.el) return;
  chart.key = key;
  chart.rootId = root.id;
  chart.map = map;
  chart.segs = [];
  chart.colors = new Map();
  chart.hl = null;
  // Top-level colours for the list rows, wherever the chart draws them.
  let at = 0;
  for (const c of root.rings) {
    if (root.size) chart.colors.set(c.id, hslCss(segHsl(hueAt(at / root.size), 0, c.dir || flat)));
    at += c.size;
  }
  if (map) { buildMap(root, flat); return; }
  const lay = (kids, a0, a1, depth, hue, chain, parentSize) => {
    if (!kids || depth >= RING.length || !parentSize) return;
    let a = a0;
    for (const c of kids) {
      const span = (a1 - a0) * c.size / parentSize;
      if (span < 0.008) break;
      const h = depth === 0 ? hueAt(a / TAU) : hue;
      const color = hslCss(segHsl(h, depth, c.dir || flat));
      let r0 = R0;
      for (let i = 0; i < depth; i++) r0 += RING[i];
      const ch = chain.concat(c.id);
      chart.segs.push({ id: c.id, name: c.name, cat: c.cat, title: c.title, size: c.size, dir: c.dir, hasKids: !!(c.kids && c.kids.length),
                        a0: a, a1: a + span, r0, r1: r0 + RING[depth], color, chain: ch });
      if (c.kids) lay(c.kids, a, a + span, depth + 1, h, ch, c.size);
      a += span;
    }
  };
  lay(root.rings, 0, TAU, 0, 0, [], root.size);
  const paths = chart.segs.map((s, i) =>
    `<path data-act="seg" data-i="${i}"${testIdAttr('seg', s)} fill="${s.color}" d="${s.d = arcPath(s.r0, s.r1, s.a0, s.a1)}"/>`).join('');
  const el = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  el.setAttribute('viewBox', '0 0 900 900');
  el.setAttribute('id', 'chart');
  el.setAttribute('class', 'abs');
  el.innerHTML = paths;
  el.dataset.view = `${root.id}:rings`;
  chart.el = el;
  chart.segs.forEach((s, i) => { s.el = el.childNodes[i]; });
}

// Squarified treemap (Bruls, Huizing, van Wijk): `areas`, biggest first and
// adding up to w * h, as [x, y, w, h] each, in rows along the shorter side so
// the boxes stay close to square.
function squarify(areas, x, y, w, h) {
  const out = [];
  let i = 0;
  while (i < areas.length && w > 0 && h > 0) {
    const side = Math.min(w, h);
    const worst = (sum, lo, hi) => Math.max(side * side * hi / (sum * sum), sum * sum / (side * side * lo));
    let j = i + 1, sum = areas[i], cur = worst(sum, areas[i], areas[i]);
    while (j < areas.length) {
      const next = worst(sum + areas[j], areas[j], areas[i]);
      if (next > cur) break;
      sum += areas[j]; cur = next; j++;
    }
    const thick = sum / side;
    let off = 0;
    for (let k = i; k < j; k++) {
      const len = areas[k] / thick;
      out.push(w >= h ? [x, y + off, thick, len] : [x + off, y, len, thick]);
      off += len;
    }
    if (w >= h) { x += thick; w -= thick; } else { y += thick; h -= thick; }
    i = j;
  }
  return out;
}

// The map: what the folder holds as boxes sized by space, plain divs (cheap
// for the console's browser), the biggest folders split into what they hold.
// Boxes are placed in % of their parent, so the map fills whatever height the
// title above it leaves; MAP_W x MAP_H is its usual size, which shapes them.
const MAP_W = 780, MAP_H = 590;
function buildMap(root, flat) {
  const fs = settings.textSize;
  const labelH = Math.round(36 * fs);
  const tiles = (kids, parentSize, w, h, depth, hue, chain) => {
    if (!kids || !parentSize || w < 4 || h < 4) return '';
    const scale = w * h / parentSize;
    // What is too small to list (or to draw) stays as the parent's background.
    const list = kids.filter((c) => c.size > 0).map((c, i) => ({ c, i })).sort((a, b) => b.c.size - a.c.size);
    const rest = parentSize - list.reduce((t, x) => t + x.c.size, 0);
    if (rest > 0) list.push({ c: null, size: rest });
    list.sort((a, b) => (b.c ? b.c.size : b.size) - (a.c ? a.c.size : a.size));
    const rects = squarify(list.map((x) => (x.c ? x.c.size : x.size) * scale), 0, 0, w, h);
    // Hues by place among the siblings, as in the list order.
    const starts = new Map();
    if (depth === 0) { let a = 0; for (const c of kids) { starts.set(c, a / parentSize); a += c.size; } }
    let html = '';
    list.forEach((x, k) => {
      const c = x.c, r = rects[k];
      if (!c || !r || r[2] < 3 || r[3] < 3) return;
      const hh = depth === 0 ? hueAt(starts.get(c)) : hue;
      const hsl = segHsl(hh, depth, c.dir || flat);
      const ch = chain.concat(c.id), i = chart.segs.length;
      const seg = { id: c.id, name: c.name, cat: c.cat, title: c.title, size: c.size, dir: c.dir, hasKids: !!(c.kids && c.kids.length),
                    color: hslCss(hsl), chain: ch };
      chart.segs.push(seg);
      const [pw, ph] = [r[2], r[3]];
      const named = pw >= 76 * fs && (depth ? ph >= 28 * fs : ph >= 34 * fs);
      // A big enough folder shows what it holds under a one-line label.
      const open = depth === 0 && seg.hasKids && named && pw >= 130 * fs && ph >= 120 * fs;
      const tall = !open && ph >= 66 * fs && pw >= 100 * fs;
      const label = named ? `<div class="tl${tall ? ' tall' : ''}"><span class="tn">${esc(c.title || itemName(c))}</span><span class="ts">${fmtSize(c.size)}</span></div>` : '';
      const inner = open ? `<div class="tk" style="top:${labelH}px">${tiles(c.kids, c.size, pw - 8, ph - labelH - 4, depth + 1, hh, ch)}</div>` : '';
      const pct = (v, of) => (v / of * 100).toFixed(3) + '%';
      html += `<div class="tile d${depth}" data-act="seg" data-i="${i}"${testIdAttr('seg', c)} style="left:${pct(r[0], w)};top:${pct(r[1], h)};width:${pct(pw, w)};height:${pct(ph, h)};background:${seg.color};color:${inkOn(hsl)}">${label}${inner}</div>`;
    });
    return html;
  };
  const el = document.createElement('div');
  el.id = 'tmap';
  el.innerHTML = tiles(root.rings, root.size, MAP_W, MAP_H, 0, 0, []);
  el.dataset.view = `${root.id}:map`;
  chart.el = el;
  el.querySelectorAll('[data-act="seg"]').forEach((t) => { chart.segs[Number(t.dataset.i)].el = t; });
}

// Light up the focused item's branch, dim the rest.
// The dimming and the outline fade (app.css): the chart stays on the page
// between renders (placeChart), so its transitions run on.
function lightChart(chain) {
  const fid = chain && chain.length ? chain[chain.length - 1] : null;
  const s = fid == null ? null : chart.segs.find((x) => x.id === fid);
  const lit = s && chart.hl !== s;
  if (lit && !chart.map) {
    // Moved last to draw on top, which drops its drawn state: draw it again
    // before it changes, or it would light up at once.
    s.el.parentNode.appendChild(s.el);
    void s.el.getBoundingClientRect();
  }
  for (const x of chart.segs) {
    const on = fid == null || x.chain.includes(fid) || chain.includes(x.id);
    x.el.classList.toggle('dim', !on);
  }
  if (chart.hl && chart.hl.id !== fid) {
    if (!chart.map) chart.hl.el.setAttribute('d', chart.hl.d);
    chart.hl.el.classList.remove('hl');
    chart.hl = null;
  }
  if (lit) {
    s.el.classList.add('hl');
    if (!chart.map) s.el.setAttribute('d', arcPath(s.r0, s.r1 + 10, s.a0, s.a1));
    chart.hl = s;
  }
}

// ================================================================ render

// render() rebuilds the screen from HTML, so nothing would animate: the focus
// would jump from row to row and a switch snap to its other side. An element
// that is the same thing as before (the same data-slide, or the same data-act
// key showing the same text) but has other classes is drawn with its old
// classes first, then the new ones, so its CSS transitions play. A render in
// the middle of one (setSetting renders again when the console answers)
// carries it on from where it got to: the transition starts with a negative
// delay (--slide-t0). A row showing another item, after opening a folder or
// sorting, is new and is drawn at once, and so is one the list scrolled.
const SLIDE_MS = 200;  // the longest of those transitions in app.css
const slides = new Map();  // key -> { from, to, at }
const SLIDE_SEL = '[data-slide], [data-act]:not([data-act="seg"])';  // not the chart's thousands of segments
const slideKey = (el) => el.dataset.slide ||
  `${el.dataset.act}/${el.dataset.r || ''}/${el.dataset.i || ''}/${el.dataset.p || ''}/${el.dataset.v || ''}`;

// CSS `ease` (cubic-bezier(.25, .1, .25, 1)): how far along a transition is at
// time p (0..1), and the time it is that far along.
function ease(p) {
  const bz = (t, a, b) => 3 * a * t * (1 - t) ** 2 + 3 * b * t * t * (1 - t) + t ** 3;
  let lo = 0, hi = 1;
  for (let n = 0; n < 20; n++) { const t = (lo + hi) / 2; if (bz(t, .25, .25) < p) lo = t; else hi = t; }
  return bz((lo + hi) / 2, .1, 1);
}
function easeTime(y) {
  let lo = 0, hi = 1;
  for (let n = 0; n < 20; n++) { const p = (lo + hi) / 2; if (ease(p) < y) lo = p; else hi = p; }
  return (lo + hi) / 2;
}

// How long the element's transitions run (the longest), in ms.
function slideMs(el) {
  const d = getComputedStyle(el).transitionDuration.split(',').map((x) => parseFloat(x) * (x.includes('ms') ? 1 : 1000));
  return Math.min(SLIDE_MS, Math.max(0, ...d));
}

// Where an element sits: its place among its siblings, and its parent's
// classes (a list at its end lines up from the bottom).
const slideSlot = (el) => `${Array.prototype.indexOf.call(el.parentNode.children, el)}/${el.parentNode.className}`;

// How far an element's fade has run, as the browser has it: the longest of
// its transitions (its own or its parts', not those of a part that fades by
// itself), as { ms: time into it, len: its length }. No transition left: it
// is done. null when the browser cannot tell (no Web Animations): the clock
// is used then. The clock is not enough on its own: the browser starts a
// transition a frame or so after the class changes, so a fade turned back
// by the clock would start from further along than the row got, and jump.
function slideRun(el) {
  if (!el.getAnimations) return null;
  let run = { ms: 0, len: 0 };
  for (const e of [el, ...el.querySelectorAll('*')]) {
    if (e !== el && e.closest(SLIDE_SEL) !== el) continue;
    for (const a of e.getAnimations()) {
      if (!('transitionProperty' in a)) continue;  // a CSS transition, not an animation
      const t = a.effect.getComputedTiming();
      // Not started yet (the frame after the change): at its start, which the delay sets.
      if (t.duration > run.len) run = { ms: (t.localTime || 0) - t.delay, len: t.duration };
    }
  }
  return run;
}

function slideState(root) {
  const m = new Map();
  for (const el of root.querySelectorAll(SLIDE_SEL)) {
    const k = slideKey(el);
    m.set(k, { cls: el.className, text: el.textContent, slot: slideSlot(el), run: slides.has(k) ? slideRun(el) : null });
  }
  return m;
}

// Gives the elements their old classes and returns what puts the new ones
// back. Nothing may read layout in between except to draw the old classes:
// placeChart reads the map's box, and moves elements, in between.
function playSlides(root, before) {
  const now = performance.now(), play = [], back = [];
  for (const el of root.querySelectorAll(SLIDE_SEL)) {
    const k = slideKey(el), to = el.className, was = before.get(k);
    // Moved, as rows do when the list scrolls: drawn at once, so the lit
    // place stays where it is instead of a lit row moving off and fading there.
    if (was && (was.text !== el.textContent || was.slot !== slideSlot(el))) { slides.delete(k); continue; }
    let s = slides.get(k);
    let run = was && was.run;
    const live = run ? run.ms < run.len : s && now - s.at < SLIDE_MS;
    if (was && was.cls !== to) {
      // Turned back before it got there (the focus passing over a row): it
      // goes back from where it got to, not from the far end, or the row
      // would light up fully again and fade from there.
      if (s && s.from === to && s.to === was.cls && live) back.push([el, run ? run.ms / run.len : null, (now - s.at) / s.k]);
      slides.set(k, s = { from: was.cls, to, at: now, k: 1 });
      run = null;  // a new fade, from its start
    } else if (!live) { slides.delete(k); continue; }
    if (!s || s.to !== to) continue;
    // Carried on from where it got to: as far as the browser had it, or by the clock.
    el.style.setProperty('--slide-t0', `${run ? -Math.round(run.ms) : Math.round(s.at - now)}ms`);
    if (s.k < 1) el.style.setProperty('--slide-k', s.k.toFixed(4));
    el.className = s.from;
    play.push([el, to, s]);
  }
  // Only now, with every element on its old classes: reading a style before
  // would draw the others' new classes, and they would not fade.
  for (const [el, q, done] of back) {
    // `q` is how far along its curve the way there got, as the browser has
    // it (`done` the clock's guess, in its own time, without Web Animations).
    // The way back starts at the point of its curve that is that far from its
    // end, and, as the browser does, takes only as long as the way there got
    // (the share of the change it made): k shortens the rest of its curve to that.
    const d = slideMs(el), s = slides.get(slideKey(el));
    const got = q != null ? (q < 1 ? ease(Math.max(0, q)) : 1) : d > done ? ease(done / d) : 1;
    const t = d * easeTime(1 - got), k = Math.min(1, Math.max(.05, got * d / Math.max(1, d - t)));
    s.at = now - t * k;
    s.k = k;
    el.style.setProperty('--slide-t0', `${-Math.round(t * k)}ms`);
    el.style.setProperty('--slide-k', k.toFixed(4));
  }
  // Long done by any reckoning (the browser may start a fade a frame late).
  for (const [k, s] of slides) if (now - s.at >= SLIDE_MS * 2) slides.delete(k);
  return () => {
    if (!play.length) return;
    void root.offsetWidth;  // draw the old classes before the new ones
    for (const [el, to] of play) el.className = to;
    // The transitions start on the next frame, not now: the clock (used
    // without Web Animations) times them from it.
    const off = play.map(([, , s]) => [s, now - s.at]);
    requestAnimationFrame((ts) => { for (const [s, o] of off) s.at = ts - o; });
  };
}

// Put the chart in its place among the screen's elements: the rings under the
// centre disc, the map over its box (the column above and below it holds the
// name and size). A chart left on the page (kept) is not moved: the elements
// that go after it are.
function placeChart(main, kept, fade) {
  const box = chart.map && main.querySelector('.mapbox');
  if (chart.map && !box) { chart.el.remove(); return; }
  const at = chart.map ? box.parentNode.nextSibling : main.querySelector('.center');
  // Put on the page (another folder or chart, or back on this screen): it fades in.
  if (!kept) { chart.el.classList.toggle('fadein', !!fade); main.insertBefore(chart.el, at); }
  else if (at && at !== kept) {
    const r = document.createRange();
    r.setStartBefore(at);
    r.setEndBefore(kept);
    main.insertBefore(r.extractContents(), kept.nextSibling);
  }
  if (box) {
    const col = box.parentNode, st = chart.el.style;
    st.left = `${col.offsetLeft + box.offsetLeft}px`;
    st.top = `${col.offsetTop + box.offsetTop}px`;
    st.width = `${box.offsetWidth}px`;
    st.height = `${box.offsetHeight}px`;
  }
}

// Where the tabs' pill was last drawn (its style): tabs differ in width, so
// it is measured from the lit tab once the screen is laid out. A screen
// without tabs forgets it, so the next scan opens with the pill already on
// its tab instead of sliding over from the one lit before.
let tabPill = '';
function placeTabPill(main) {
  const pill = main.querySelector('.tpill'), on = pill && pill.parentNode.querySelector('.tab.on');
  if (!pill) tabPill = '';
  if (!on) return;
  tabPill = `transform:translateX(${on.offsetLeft}px);width:${on.offsetWidth}px`;
  if (pill.style.cssText !== tabPill) pill.style.cssText = tabPill;
}

// The Biggest Files list (not a folder's contents) and the chart fade over
// when they show something else: the old one, left on the page as a ghost
// (no clicks, no data-act), fades out over the new one, which fades in. A
// list is drawn afresh by every render, so its fade-in is carried on from
// where it got to (a negative animation-delay); the chart and the ghosts stay
// on the page, so theirs just run. Moving the focus or scrolling fades nothing.
const FADE_MS = 250;  // .fadein in app.css
let rowsSig = null;   // what the list drawn by this render shows (wrapRows)
let rowsFade = { sig: null, at: -1e9 };  // the list last drawn, and when it began to fade in

function ghost(el) {
  const o = Math.min(1, parseFloat(getComputedStyle(el).opacity) || 0);
  el.classList.add('ghost');
  el.classList.remove('fadein');
  for (const e of [el, ...el.querySelectorAll('[data-slide], [data-act]:not([data-act="seg"])')]) {
    delete e.dataset.slide;
    delete e.dataset.act;
  }
  el.style.animation = 'none';
  el.style.opacity = String(o);
  void el.getBoundingClientRect();  // drawn at its opacity before it fades from there (the rings are an SVG: no offsetWidth)
  const ms = Math.round(FADE_MS * o);
  el.style.transition = `opacity ${ms}ms ease`;
  el.style.opacity = '0';
  setTimeout(() => el.remove(), ms + 50);
}

// Screens that show a job in progress (aria-busy on #main).
const BUSY_SCREENS = new Set(['scanning', 'deleting', 'moving', 'reporting', 'updating']);

// Each screen shown goes into the PS5's log: what the user did before a crash.
let uiLogged = '';
function logScreen() {
  if (S.screen === uiLogged || S.screen === 'offline') return;
  uiLogged = S.screen;
  // Plain fetch, not api(): a refused line must not open the password dialog.
  fetch('/api/ui?screen=' + encodeURIComponent(S.screen), { method: 'POST', headers: { 'X-DSA': '1' } }).catch(() => {});
}

function render() {
  logScreen();
  savePlace();
  rowsSig = null;
  const main = $('#main');
  let html = '';
  let hints = '';
  switch (S.screen) {
    case 'home': [html, hints] = renderHome(); break;
    case 'scanning': [html, hints] = renderProgress('scan'); break;
    case 'deleting': [html, hints] = renderProgress('delete'); break;
    case 'moving': [html, hints] = renderProgress('move'); break;
    case 'reporting': [html, hints] = renderProgress('report'); break;
    case 'updating': [html, hints] = renderUpdating(); break;
    case 'offline': [html, hints] = renderOffline(); break;
    case 'browse': [html, hints] = renderBrowse(); break;
    case 'review': [html, hints] = renderReview(); break;
    case 'settings': [html, hints] = renderSettings(); break;
    default: break;
  }
  // While a job runs, the screen says so to assistive technology.
  main.setAttribute('aria-busy', String(BUSY_SCREENS.has(S.screen)));
  const oldCards = main.querySelector('.cards');
  const cardsTop = oldCards ? oldCards.scrollTop : 0;
  const before = slideState(main);
  // The chart stays on the page from render to render, and the screen is
  // rebuilt around it: taken out and put back, it would cut its fades short
  // (and lay out its thousands of segments again).
  const browse = S.screen === 'browse';
  const kept = browse && chart.el && chart.el.parentNode === main ? chart.el : null;
  const now = performance.now();
  let chartFade = true;
  if (browse) {
    const oldRows = main.querySelector('.rows.fades:not(.ghost)');
    if (rowsSig && rowsSig !== rowsFade.sig) {
      if (oldRows) ghost(oldRows);
      rowsFade.at = now;
    }
    // The same folder drawn again (its sizes changed, a rescan) swaps at once.
    const oldChart = main.querySelector(':scope > #chart:not(.ghost), :scope > #tmap:not(.ghost)');
    if (oldChart && oldChart !== chart.el) {
      if (chart.el && oldChart.dataset.view === chart.el.dataset.view) chartFade = false;
      else ghost(oldChart);
    }
  }
  rowsFade.sig = rowsSig;
  // Ghosts stay put while they fade (moved, they would start over), and only on this screen.
  for (const n of [...main.childNodes]) {
    if (n !== kept && !(browse && n.classList && n.classList.contains('ghost'))) main.removeChild(n);
  }
  if (kept) kept.insertAdjacentHTML('beforebegin', html);
  else main.insertAdjacentHTML('afterbegin', html);
  const rowsBox = rowsSig && main.querySelector('.rows.fades:not(.ghost)');
  if (rowsBox && now - rowsFade.at < FADE_MS) {
    rowsBox.classList.add('fadein');
    rowsBox.style.animationDelay = `${Math.round(rowsFade.at - now)}ms`;
  }
  const slide = playSlides(main, before);
  if (browse && chart.el) placeChart(main, kept, chartFade);
  slide();
  if (S.screen === 'browse') fitRows(main);
  placeTabPill(main);
  $('#hints').innerHTML = S.dialog && hints ? dialogs.hints() : hints;
  document.documentElement.dataset.dialog = S.dialog ? '1' : '';
  document.documentElement.dataset.screen = S.screen;  // the status bar shows on home only
  if (S.screen === 'home') {
    // Rebuilding the buttons on each focus change must not restart the beat.
    $('.home-btn .heart').style.animationDelay = `-${now % 4000}ms`;
    // Leave room for long translated actions at large interface sizes.
    const title = $('.home-title');
    const space = $('.home-actions').offsetLeft - title.offsetLeft - 32;
    if (title.offsetWidth > space) title.style.fontSize = Math.floor(56 * settings.textSize * space / title.offsetWidth) + 'px';
  }
  if (S.screen === 'home' || S.screen === 'settings') revealHomeFocus(cardsTop);
  if (S.screen === 'browse') fitMenuBar();
  if (S.screen === 'browse' && chart.el && chart.el.parentNode) {
    const f = focusedItem();
    let chain = null;
    if (S.hover) chain = S.hover.chain;
    else if (f) chain = [f.cid || f.id];
    lightChart(chain || []);
  }
  renderDialog();
  syncHistory();
  if (!stageShown) showStage();
}

// The stage stays hidden (theme background only) until its first screen is
// drawn and the fonts are in, so nothing is seen half drawn or in a fallback font.
let stageShown = false;
function showStage() {
  stageShown = true;
  const show = () => { document.documentElement.dataset.ready = '1'; };
  const fonts = document.fonts && document.fonts.ready;
  if (!fonts) { show(); return; }
  Promise.race([fonts, new Promise((r) => setTimeout(r, 800))]).then(show, show);
}

// The controller button each hint glyph stands for, for its accessible name.
const BUTTON_NAMES = {
  cross: N_('Cross'), circle: N_('Circle'), square: N_('Square'), triangle: N_('Triangle'),
  options: N_('Options'), dpad: N_('D-pad'), lstick: N_('Left stick'),
};

function hint(glyph, label, a) {
  const at = a ? ` data-act="hint" data-a="${a}" role="button"` : '';
  const name = BUTTON_NAMES[glyph] ? t('{button}: {action}', { button: t(BUTTON_NAMES[glyph]), action: label }) : label;
  return `<div class="hint"${at} aria-label="${esc(name)}">${GLYPH[glyph]}<span>${esc(label)}</span></div>`;
}

function header(title, sub, tabs) {
  const st = S.storage;
  let h = `<div class="abs hdr-icon">${driveIcon(st ? st.kind : 'internal')}</div>
    <div class="abs hdr-title ellipsis">${esc(title)}</div>
    <div class="abs hdr-sub ellipsis">${esc(sub)}</div>`;
  if (tabs) {
    const names = [t('Folders'), t('Biggest Files'), t('Games'), t('Apps'), t('Clean Up')];
    // The lit tab's background: one pill, drawn where it last was, which
    // placeTabPill then slides to the tab now lit.
    h += `<div class="abs tabs${S.mfocus === TABS ? ' focus' : ''}">${GLYPH.l1}<div class="track" role="tablist"><i class="tpill${tabPill ? '' : ' now'}" style="${tabPill}"></i>
      ${shownTabs().map((k) => `<div class="tab${S.tab === k ? ' on' : ''}" data-act="tab" data-i="${k}" data-testid="tab:${k}" role="tab" aria-selected="${S.tab === k}">${esc(names[k])}</div>`).join('')}
      </div>${GLYPH.r1}</div>`;
  }
  if (st && st.total) {
    const used = 1 - st.free / st.total;
    h += `<div class="abs space">${esc(t('{free} available of {total}', { free: fmtSize(st.free), total: fmtSize(st.total) }))}
      <div class="bar"><i class="${used > 0.9 ? 'full' : ''}" style="width:${(used * 100).toFixed(1)}%"></i></div></div>`;
  }
  return h;
}

function renderHome() {
  let h = `<div class="abs home-title">Disk Space Analyzer</div>
    <div class="abs home-actions">${homeBtns(-3)}</div>
    <div class="abs cards">`;
  const card = (s, i) => {
    const used = s.total ? 1 - s.free / s.total : 0;
    return `<div class="card${i === S.hfocus ? ' focus' : ''}" data-act="storage" data-i="${i}"${testIdAttr('storage', s)} role="button"
      aria-label="${esc(t('Scan {drive}', { drive: ts(s.name) }))}">
      <div class="ico">${driveIcon(s.kind)}</div>
      <div class="name ellipsis">${esc(ts(s.name))}</div>
      <div class="path ellipsis">${esc(s.path)}</div>
      <div class="bar"><i class="${used > 0.9 ? 'full' : ''}" style="width:${(used * 100).toFixed(1)}%"></i></div>
      <div class="info ellipsis">${esc(t('{free} free of {total} · {used} used', { free: fmtSize(s.free), total: fmtSize(s.total), used: fmtSize(s.total - s.free) }))}</div>
    </div>`;
  };
  // Two sections alike: the storages (internal drives first), then the app's other actions.
  h += `<div class="group-title with-desc">${esc(t('Analyze Storage'))}</div>` +
       `<div class="group-desc">${esc(t('Choose a storage to scan'))}</div>`;
  h += S.storages.length ? `<div class="grid">${S.storages.map(card).join('')}</div>`
    : `<div class="group-empty">${esc(t('No storage found'))}</div>`;
  h += `<div class="group-title">${esc(t('section|Other'))}</div><div class="grid">${homeBtns(-2)}</div>`;
  if (S.clip) {
    const n = S.clip.length, size = fmtSize(clipBytes());
    h += `<div class="group-note"><span class="pill move">${esc(S.clipMode === 'move'
      ? tn(n, '{n} to move · {size} · scan a storage, open a folder', '{n} to move · {size} · scan a storage, open a folder', { size })
      : tn(n, '{n} cut · {size} · scan a storage, open a folder', '{n} cut · {size} · scan a storage, open a folder', { size }))}</span></div>`;
  }
  h += '</div>';
  const verb = S.hfocus >= 0 ? t('Scan') : t('Open');
  return [h, hint('cross', verb, 'confirm') + hint('dpad', t('navigate|Move'))];
}

// The storage list scrolls when it is taller than the screen (many drives, big
// text). Keep its place across renders, and after a button press bring the
// focused card, with its group's title above it, into view.
function revealHomeFocus(top) {
  const box = $('#main .cards');
  if (!box) return;
  box.scrollTop = top;
  const set = S.screen === 'settings';
  const el = (set ? S.sreveal : S.hreveal) && box.querySelector('.card.focus');
  if (set) S.sreveal = false; else S.hreveal = false;
  if (!el) return;
  const grid = el.parentNode.classList.contains('grid') ? el.parentNode : null;
  const title = grid && grid.previousElementSibling;
  const first = grid && grid.firstElementChild;
  // The first row of a group shows its title too.
  const from = title && el.offsetTop - first.offsetTop < el.offsetHeight ? title.offsetTop : el.offsetTop;
  const to = el.offsetTop + el.offsetHeight;
  if (from < box.scrollTop) box.scrollTop = from;
  else if (to > box.scrollTop + box.clientHeight) box.scrollTop = to - box.clientHeight;
}

function renderProgress(op) {
  const p = S.scan || {};
  let h;
  if (op === 'move') {
    const frac = p.goal ? Math.min(1, (p.moved || 0) / p.goal) : 0;
    h = `<div class="abs spinner"></div>
      <div class="abs spin-label">${fmtSize(Math.min(p.moved || 0, p.goal || Infinity))}</div>
      <div class="abs big-label${p.cancelling ? ' stopping' : ''}">${esc(p.cancelling ? t('Stopping the move…')
        : t('Moving to {folder}…', { folder: S.moveTo || p.dest || '' }))}</div>
      <div class="abs mid-label">${esc(t('Item {index} of {total} · {size} in all', { index: fmtNum(Math.min((p.index || 0) + 1, p.total || 1)), total: fmtNum(p.total || 1), size: fmtSize(p.goal || 0) }))}</div>
      <div class="abs progress"><i class="move" style="width:${(frac * 100).toFixed(1)}%"></i></div>
      <div class="abs path-label ellipsis">${esc(p.current || '')}</div>`;
    const wait = `<div class="muted">${esc(t('Please wait, do not turn off the console or unplug the drive.'))}</div>`;
    return [h, p.cancelling ? wait : hint('circle', t('Cancel'), 'back') + wait];
  }
  if (op === 'report') {
    const many = p.total > 1;
    const items = p.items || 0;
    const found = many
      ? tn(items, 'Drive {index} of {total} · {n} item found', 'Drive {index} of {total} · {n} items found', { index: fmtNum(Math.min(p.index || 1, p.total)), total: fmtNum(p.total) })
      : tn(items, '{n} item found', '{n} items found');
    if (p.state === 'games') {
      h = `<div class="abs spinner"></div>
        <div class="abs big-label">${esc(t('Counting game data…'))}</div>
        <div class="abs mid-label">${p.index === p.total ? esc(t('Almost done: then the report is ready')) : ''}</div>`;
    } else {
      h = `<div class="abs spinner"></div>
        <div class="abs spin-label">${fmtSize(p.bytes || 0)}</div>
        <div class="abs big-label">${esc(t('Making a report: scanning {drive}', { drive: ts(p.name || '') }))}</div>
        <div class="abs mid-label">${esc(found)}</div>
        <div class="abs path-label ellipsis">${esc(p.current || '')}</div>`;
    }
    return [h, hint('circle', t('Cancel'), 'back')];
  }
  if (op === 'scan') {
    h = `<div class="abs spinner"></div>
      <div class="abs spin-label">${fmtSize(p.bytes || 0)}</div>
      <div class="abs big-label" role="status">${esc(t('Scanning {drive}', { drive: S.storage ? ts(S.storage.name) : '' }))}</div>
      <div class="abs mid-label">${esc(tn(p.items || 0, '{n} item found', '{n} items found'))}</div>
      <div class="abs path-label ellipsis">${esc(p.current || '')}</div>`;
    return [h, hint('circle', t('Cancel'), 'back')];
  }
  // current: the path being deleted, or the payload's words for an uninstall (ts).
  const frac = p.goal ? Math.min(1, (p.freed || 0) / p.goal) : 0;
  h = `<div class="abs spinner red"></div>
    <div class="abs spin-label">${fmtSize(p.freed || 0)}</div>
    <div class="abs big-label">${esc(t('Cleaning up…'))}</div>
    <div class="abs mid-label">${esc(t('Item {index} of {total}', { index: fmtNum(Math.min((p.index || 0) + 1, p.total || 1)), total: fmtNum(p.total || 1) }))}</div>
    <div class="abs progress"><i style="width:${(frac * 100).toFixed(1)}%"></i></div>
    <div class="abs path-label ellipsis">${esc(ts(p.current) || '')}</div>`;
  return [h, `<div class="muted">${esc(t('Please wait, do not turn off the console.'))}</div>`];
}

// Progress screens poll several times a second. Only their text and bar change:
// a full render would restart the spinner on each poll (as update.js avoids too).
// The same pieces already shown are updated in place; anything else renders.
const PROGRESS_SCREEN = { scan: 'scanning', delete: 'deleting', move: 'moving', report: 'reporting' };
function refreshProgress(op) {
  const main = $('#main');
  if (S.screen !== PROGRESS_SCREEN[op] || document.documentElement.dataset.screen !== S.screen) { render(); return; }
  const shown = [...main.children];
  const tmp = document.createElement('div');
  tmp.innerHTML = renderProgress(op)[0];
  const next = [...tmp.children];
  if (S.dialog || shown.length !== next.length || next.some((e, i) => e.className !== shown[i].className)) {
    render();
    return;
  }
  next.forEach((e, i) => {
    const old = shown[i];
    if (e.classList.contains('progress')) old.firstElementChild.style.width = e.firstElementChild.style.width;
    else if (!e.classList.contains('spinner') && old.textContent !== e.textContent) old.textContent = e.textContent;
  });
}

function checkbox(item, i) {
  if (item.kind === 'game') {
    const st = gameMarkState(item);
    if (st === 'locked') return `<div class="chk">${ICON.lock}</div>`;
    return checkHtml(st === 'all' ? 'all' : st === 'some' ? 'some' : 'none', i);
  }
  if (isLocked(item)) return `<div class="chk">${ICON.lock}</div>`;
  return checkHtml(isMarked(item) ? 'all' : hasMarkedInside(item) ? 'some' : 'none', i);
}

// The box carries its state (all, some, none) and its icon the state it
// draws: drawn first with the old state (playSlides), the new icon grows in.
const CHECK_ICON = { all: 'checked', some: 'partial', none: 'box' };
function checkHtml(st, i) {
  return `<div class="chk ${st}" data-act="check" data-i="${i}">${ICON[CHECK_ICON[st]].replace('<svg', `<svg class="s-${st}"`)}</div>`;
}

// A game's folder shows its cover; a file shows its type's icon, even with a
// title ID in its name (PPSA24913-app0.pkg).
function iconHtml(item) {
  if (item.icon && item.dir) return `<img src="/api/icon?id=${encodeURIComponent(item.gid || item.name)}" alt="">`;
  if (item.dir) return ICON.folder;
  // A game's file (a .pkg dump) is named by its kind of data: its icon goes by its own name.
  return fileIcon(item.cat ? item.path.replace(/^.*\//, '') : item.name, item.path, item.save);
}

// Kinds of data in a game row, in a grid of two columns of three lines filled
// column by column: game files first, then the player's own data and the rest.
// The title's own install folder comes first, whatever its size.
// Names in English, as the payload's categories: kindName() shows them in the
// language shown (these by t(), the payload's own by ts()).
const MAIN_FILES = [N_('Game'), N_('Game (PS5)'), N_('Game (PS4)'), N_('App'), N_('App (PS5)'), N_('App (PS4)'), N_('App (Payload)')];
const GAME_FILES = [...MAIN_FILES, 'Game image', 'Installer', 'Game dump', 'PS5 title', 'Update', 'Add-ons', 'Downloads', 'Install data'];
const KIND_DOT = { Saves: '#5be0b5', Captures: '#f0a0d8', License: '#f2c46d', Metadata: '#8fa3bb', Other: '#8fa3bb' };
// A game folder's kind of data ("Game (PS5)", "Saves") in the language shown.
const kindName = (k) => (MAIN_FILES.includes(k) ? t(k) : ts(k));
// The name shown for an item: a game's folder (cat) by its kind of data.
const itemName = (x) => (x.cat ? kindName(x.name) : x.name);

function kindGrid(kinds) {
  if (kinds.length > 6) {  // six lines at most: fold the smallest into the last
    const rest = kinds.slice(5);
    kinds = kinds.slice(0, 5).concat([[tn(rest.length, '+{n} more', '+{n} more'), rest.reduce((t, k) => t + k[1], 0), true]]);
  }
  const line = ([k, v, more]) =>
    `<div class="kind"><i class="dot" style="background:${more ? 'transparent' : KIND_DOT[k] || '#6fb1ff'}"></i>
      <span class="k">${esc(more ? k : kindName(k))}</span><span class="v">${fmtSize(v)}</span></div>`;
  return `<div class="kinds"><div class="kcol">${kinds.slice(0, 3).map(line).join('')}</div>
    <div class="kcol">${kinds.slice(3).map(line).join('')}</div></div>`;
}

// Games tab: cover on the left, title, then each kind of data on its own line.
function gameRow(g, i, focused, total) {
  const by = new Map();
  for (const p of g.parts) by.set(p.name, (by.get(p.name) || 0) + p.size);
  const bySize = [...by].sort((a, b) => b[1] - a[1]);
  const kinds = bySize.filter((k) => MAIN_FILES.includes(k[0]))
    .concat(bySize.filter((k) => GAME_FILES.includes(k[0]) && !MAIN_FILES.includes(k[0])))
    .concat(bySize.filter((k) => !GAME_FILES.includes(k[0])));
  const frac = total ? g.size / total : 0;
  const color = focused ? '#fff' : chart.colors.get(g.cid) || '#6fb1ff';
  const cover = g.icon ? `<img src="/api/icon?id=${encodeURIComponent(g.gid)}" alt="">` : ICON.folder;
  const tid = g.sub ? `<span class="tid">${esc(g.sub)}</span>` : '';
  const ago = g.played ? t('Saved {when}', { when: fmtAgo(g.played) }) : g.changed ? t('Changed {when}', { when: fmtAgo(g.changed) }) : '';
  const when = fmtAgo(g.played || g.changed) ? `<div class="when">${esc(ago)}</div>` : '';
  return `<div class="row game-card${focused ? ' focus' : ''}" data-act="row" data-i="${i}"${testIdAttr('row', g)}>
    ${checkbox(g, i)}<div class="cov">${cover}</div>
    <div class="mid"><div class="top"><div class="name ellipsis">${esc(g.name)}${tid}</div>${when}
        <div class="size">${fmtSize(g.size)}</div></div>
      ${kindGrid(kinds)}
      <div class="rbar"><i style="width:${(frac * 100).toFixed(2)}%;background:${color}"></i></div></div>
  </div>`;
}

// Biggest Files: a file as a card: the file's icon (never the game's cover),
// the name with when it changed and its size, the game it is for, where it
// is, and its share of the storage.
function fileRow(item, i, focused) {
  const cover = fileIcon(item.name, item.path, item.save);
  const game = item.title || item.ptitle;
  const all = S.rootNode ? S.rootNode.size : 0, frac = all ? item.size / all : 0;
  const color = focused ? '#fff' : chart.colors.get(item.id) || '#b9cce4';
  const when = fmtAgo(item.mtime) ? `<div class="when">${esc(t('Changed {when}', { when: fmtAgo(item.mtime) }))}</div>` : '';
  const tag = game ? `<div class="gtag ellipsis">${esc(game)}</div>` : '';
  return `<div class="row game-card file-card${focused ? ' focus' : ''}" data-act="row" data-i="${i}"${testIdAttr('row', item)}>
    ${checkbox(item, i)}<div class="fbody"><div class="cov">${cover}</div>
    <div class="mid"><div class="top"><div class="name ellipsis">${esc(item.name)}</div>
        <div class="size">${fmtSize(item.size)}</div></div>
      <div class="folder ellipsis">${breakPath(shortPath(item.folder))}</div>
      <div class="meta">${tag}${when}</div>
      <div class="rbar"><i style="width:${(frac * 100).toFixed(2)}%;background:${color}"></i></div></div></div>
  </div>`;
}

// Clean Up: a card like Biggest Files', with the game's cover (or the item's icon),
// the name with its size, why it is likely a leftover (up to two lines, so the
// whole reason shows), then the game it is for, where it is, and Safe / Check.
function cleanRow(item, i, focused) {
  const gid = item.icon && item.gid ? item.gid : item.picon ? item.pgid : '';
  const cover = gid ? `<img src="/api/icon?id=${encodeURIComponent(gid)}" alt="">` : iconHtml(item);
  const game = item.title || item.ptitle;
  // No tag when the name already says it (Hogwarts Legacy [PPSA01603].pkg): the folder gets the room.
  const plain = (t) => String(t).toLowerCase().replace(/[^a-z0-9]/g, '');
  const tag = game && !plain(item.name).includes(plain(game)) ? `<div class="gtag ellipsis">${esc(game)}</div>` : '';
  return `<div class="row game-card clean-card${focused ? ' focus' : ''}" data-act="row" data-i="${i}"${testIdAttr('row', item)}>
    ${checkbox(item, i)}<div class="cov">${cover}</div>
    <div class="mid"><div class="top"><div class="name ellipsis">${esc(item.name)}</div>
        <div class="size">${fmtSize(item.size)}</div></div>
      <div class="reason${item.safe ? ' safe' : ''}">${esc(ts(item.reason))}</div>
      <div class="meta">${tag}<div class="folder ellipsis">${esc(shortPath(item.folder))}</div>
        <div class="badge${item.safe ? ' safe' : ''}">${esc(item.safe ? t('Safe') : t('Check'))}</div></div></div>
  </div>`;
}

function row(item, i, focused, style, parentSize) {
  if (style === 3) return gameRow(item, i, focused, parentSize);
  if (style === 1) return fileRow(item, i, focused);
  let mid, sub = '';
  if (style === 4) {
    // Games tab: one of a game's folders.
    const frac = parentSize ? item.size / parentSize : 0;
    const color = focused ? '#fff' : chart.colors.get(item.cid) || '#6fb1ff';
    // Two lines of details: the folder's volume and path.
    const info = `<div class="info ellipsis">${esc(ts(item.volume))}</div><div class="info ellipsis">${esc(item.path)}</div>`;
    mid = `<div class="name ellipsis">${esc(itemName(item))}</div>${info}
      <div class="rbar"><i style="width:${(frac * 100).toFixed(2)}%;background:${color}"></i></div>`;
    sub = item.error ? t('partly unreadable') : sortByDate() ? fmtAgo(item.mtime, true) : fmtPct(frac);
  } else if (style === 0) {
    const frac = parentSize ? item.size / parentSize : 0;
    const color = focused ? '#fff' : chart.colors.get(item.id) || (item.dir ? '#6fb1ff' : '#b9cce4');
    // A game folder keeps its name; the game's name follows it as a tag. So
    // does a package or disk image holding a game, as app.pkg in its folder.
    const holds = !item.dir && ['pkg', 'disk'].includes(fileKind(item.name, item.path));
    const tag = item.title || (holds && item.ptitle);
    mid = `<div class="nline"><div class="name ellipsis">${esc(item.name)}</div>${tag ? `<div class="gtag ellipsis">${esc(tag)}</div>` : ''}</div>
      <div class="rbar"><i style="width:${(frac * 100).toFixed(2)}%;background:${color}"></i></div>`;
    sub = item.mount ? t('volume') : item.error ? t('partly unreadable') : sortByDate() ? fmtAgo(item.mtime, true) : fmtPct(frac);
  } else {
    const folder = item.path.replace(/\/[^/]*$/, '') || '/';
    // The game it is for, or the one whose folder it sits in.
    const game = item.title || item.ptitle;
    const where = (game ? game + ' · ' : '') + shortPath(folder);
    mid = `<div class="name ellipsis">${esc(itemName(item))}</div><div class="folder ellipsis">${esc(where)}</div>`;
    if (item.dir) sub = tn(item.files, '{n} file', '{n} files');
  }
  const game = style === 4 ? ' tall' : '';
  return `<div class="row${focused ? ' focus' : ''}${game}" data-act="row" data-i="${i}"${testIdAttr('row', item)}>
    ${checkbox(item, i)}<div class="ico">${iconHtml(item)}</div>
    <div class="mid">${mid}</div>
    <div class="right"><div class="size">${fmtSize(item.size)}</div><div class="sub">${esc(sub)}</div></div>
  </div>`;
}

// A path for a row that shows it whole: it breaks onto the next line after a slash.
const breakPath = (p) => esc(p).replace(/\//g, '/<wbr>');

// Paths relative to the scanned storage read better.
function shortPath(p) {
  const root = S.storage ? S.storage.path : '';
  if (root && root !== '/' && p.startsWith(root)) return (ts(S.storage.name) || root) + p.slice(root.length);
  return p;
}

// A list's rows: the vis that fit, plus the next one peeking in at the bottom.
// At the end of a long list the rows sit at the bottom and the one before peeks in at the top.
function listRows(list, scroll, vis, draw, menu = true) {
  const end = list.length > vis && scroll >= list.length - vis;
  const from = end ? scroll - 1 : scroll, to = Math.min(list.length, scroll + vis + 1);
  let h = `<div class="abs rows${menu ? ' m' : ''}${end ? ' end' : ''}">`;
  for (let i = from; i < to; i++) h += draw(list[i], i);
  return h + '</div>';
}

// Folders and Biggest Files: rows as tall as their whole name, path and tag.
// More are drawn than fit, in steps of vis around the scroll, so a row keeps
// its place among them while the list scrolls; fitRows then moves them so the
// first row is at the top (at the end, the last at the bottom).
// fade: false for a folder's contents, which change at once as folders open and close.
function wrapRows(list, fk, sk, vis, draw, id, fade = true) {
  // Another tab, sort or filter, or items added or gone: render() fades the list over.
  if (fade) rowsSig = [id, S.sort, S.btype, list.length].join('|');
  const lo = Math.max(0, (Math.floor(S[sk] / vis) - 1) * vis), hi = Math.min(list.length, lo + 4 * vis);
  let h = `<div class="abs rows m wrap${fade ? ' fades' : ''}" data-fk="${fk}" data-sk="${sk}" data-n="${list.length}" data-list="${esc(id)}"><div class="rin">`;
  for (let i = lo; i < hi; i++) h += draw(list[i], i);
  return h + '</div></div>';
}

// Where the rows of the list on screen were last drawn: which row is first and
// how far down it starts, for that list (wrapRows' id).
let rowsPlace = null;
// Once a wrapRows list is laid out: scrolls on until the focused row shows
// whole, moves the rows up to the scroll (or, at the end, the last to the
// bottom) and hides those outside. Rows that moved are drawn at once, as any
// list's are when it scrolls, so the lit place stays where it is.
function fitRows(main) {
  const box = main.querySelector('.rows.wrap:not(.ghost)'), inner = box && box.firstElementChild;
  const rows = inner ? [...inner.children] : [];
  if (!rows.length) return;
  const { fk, sk, list: id } = box.dataset, n = +box.dataset.n, H = box.clientHeight;
  const lo = +rows[0].dataset.i, last = lo + rows.length - 1;
  const top = (i) => rows[i - lo].offsetTop, bottom = (i) => top(i) + rows[i - lo].offsetHeight;
  const f = Math.max(lo, Math.min(S[fk], last));
  let s = Math.max(lo, Math.min(S[sk], f));
  while (s < f && bottom(f) - top(s) > H) s++;
  S[sk] = s;
  let shift = top(s);
  const end = last === n - 1 && bottom(last) - shift <= H;
  if (end) shift = Math.max(top(lo), bottom(last) - H);
  inner.style.transform = shift ? `translateY(${-shift}px)` : '';
  let first = '';
  for (const r of rows) {
    const y = r.offsetTop - shift, out = y + r.offsetHeight <= 0 || y >= H;
    r.style.visibility = out ? 'hidden' : '';
    if (!out && !first) first = `${r.dataset.i}/${y}`;
  }
  box.classList.toggle('cut', shift < top(s));  // the row above peeks in, cut at the top
  if (rowsPlace && rowsPlace.id === id && rowsPlace.first !== first) {
    for (const el of inner.querySelectorAll(SLIDE_SEL)) slides.delete(slideKey(el));
    inner.classList.add('now');
    void inner.offsetWidth;
    inner.classList.remove('now');
  }
  rowsPlace = { id, first };
}

function scrollbar(first, total, vis = VIS, review = false) {
  if (total <= vis) return '';
  const h = review ? ROWS_H : LIST_H, th = Math.max(40, h * vis / total), ty = (h - th) * first / Math.max(1, total - vis);
  return `<div class="abs scroll${review ? '' : ' m'}"><i style="top:${ty}px;height:${th}px"></i></div>`;
}

function renderBrowse() {
  resortPage();
  const st = S.storage || {};
  let h = header(ts(st.name || ''), st.path || '', true) + '<div class="abs panel"></div>' + menuBar();
  if (S.tab === 0 && S.node) {
    h += folderPanel(S.node, 'focus', 'scroll');
  } else if (S.tab === 1) {
    h += `<div class="abs panel-title">${esc(t('Biggest Files'))}</div>
      <div class="abs panel-meta">${esc(topMeta(S.biggest.length))}${sortMeta()}</div>`;
    h += wrapRows(S.biggest, 'bfocus', 'bscroll', BVIS, (x, i) => row(x, i, S.mfocus === -1 && i === S.bfocus, 1, 0), 'biggest');
    if (!S.biggest.length) h += `<div class="abs empty">${esc(noneMeta())}</div>`;
    h += scrollbar(S.bscroll, S.biggest.length, BVIS);
    const total = S.biggest.reduce((t, b) => t + b.size, 0);
    buildChart({ id: -2, size: total, rings: S.biggest.map((b) => ({ id: b.id, name: b.name, size: b.size })) }, true);
  } else if (S.tab === 4) {
    h += renderCleanup();
  } else if (isGamesTab() && S.gnode) {
    h += folderPanel(S.gnode, 'nfocus', 'nscroll');
  } else if (isGamesTab()) {
    h += renderGames();
  }

  // Center disc: what is under focus, relative to the chart root. The map has
  // no centre: the title above it names the item, a line below gives its size.
  const mapMode = S.chart !== 'rings';
  let info2 = '';
  const croot = S.tab === 0 ? S.node : fileTab() ? S.rootNode : S.gnode || S.game || gamesRoot();
  const chartShown = !!croot && (!isGamesTab() || S.gameList.length > 0) && (S.tab !== 4 || S.clean.length > 0);
  if (chartShown) {
    const f = focusedItem();
    const info = S.hover || f || croot;
    const name = nodeName(info);
    const g2 = info.sub || info.title || info.ptitle;
    const game = g2 ? `<div class="g ellipsis">${esc(g2)}</div>` : '';
    let p;
    if (info !== croot && croot.size) {
      const v = { percent: fmtPct(info.size / croot.size) };
      p = fileTab() ? t('{percent} of storage', v) : S.tab === 0 || S.gnode ? t('{percent} of folder', v)
        : S.game ? tabWord(t('{percent} of game', v), t('{percent} of app', v)) : tabWord(t('{percent} of all games', v), t('{percent} of all apps', v));
    } else p = tn(croot.files, '{n} file', '{n} files');
    if (mapMode) info2 = `<b>${fmtSize(info.size)}</b> &middot; ${esc(p)}`;
    else h += `<div class="abs center" data-act="center"><div class="n ellipsis">${esc(name)}</div>${game}
      <div class="s">${fmtSize(info.size)}</div><div class="p">${esc(p)}</div></div>`;
  }

  // Above the chart: the whole name of what is in focus (or under the
  // pointer), wrapping as needed, since rows and the centre disc cut it.
  // Game folders show the game's name with the title ID; anything else of a
  // game (a file, a dump, a folder inside its folder) its own name with the
  // game's on a line below.
  let ct = null;
  if (isGamesTab() && !S.gnode) {
    const hg = S.hover && !S.game ? S.gameList.find((x) => x.cid === S.hover.chain[0]) : null;
    const g = S.game || hg || S.gameList[S.gfocus];
    if (g) ct = { name: g.name, sub: g.sub };
  } else {
    const it = S.hover || focusedItem() || (S.tab === 0 ? S.node : S.gnode);
    const gameFolder = it && it.dir && it.title && /^[A-Z]{4}\d{5}$/.test(it.name);
    if (gameFolder) ct = { name: it.title, sub: nodeName(it) };
    else if (it) ct = { name: nodeName(it), game: it.title || it.ptitle };
  }
  const ctHtml = ct ? `<div class="ct-n">${esc(ct.name)}${ct.sub ? `<span class="tid">${esc(ct.sub)}</span>` : ''}</div>
      ${ct.game ? `<div class="ct-g ellipsis">${esc(ct.game)}</div>` : ''}` : '';
  // Under the chart, what the payload says about the focused item, in the
  // language shown: Clean Up's reason for it (its own tab has it on the card),
  // then what deleting it would warn about, as Review & Clean says it. No
  // warning for a locked item (the hints bar says why), except saves: they
  // are locked only until Settings allows deleting them.
  const wi = chartShown && !S.hover ? focusedItem() : null;
  const lock = wi && lockReason(wi);
  let warnHtml = '';
  if (wi && wi.note && S.tab !== 4) warnHtml += `<div class="note${wi.noteSafe ? ' safe' : ''}">${esc(ts(wi.note))}</div>`;
  if (wi && wi.warn && (!lock || lock === LOCKS.saves)) warnHtml += `<div>${esc(ts(wi.warn))}</div>`;
  if (mapMode) {
    h += `<div class="abs mapcol"><div class="ctitle">${ctHtml}</div><div class="mapbox"></div>
      <div class="mapinfo">${info2}</div><div class="cinfo">${warnHtml}</div></div>`;
  } else {
    if (ct) h += `<div class="abs ctitle">${ctHtml}</div>`;
    if (chartShown) h += `<div class="abs cinfo">${warnHtml}</div>`;
  }

  let hints = hint('cross', fileTab() ? t('Show in Folder') : t('Open'), 'confirm') + hint('circle', t('Back'), 'back') +
    hint('square', t('item|Select'), 'mark') + hint('dpad', t('navigate|Move')) + hint('lstick', t('Cursor'));
  if (S.clip) {
    hints += `<div class="hint-right"><div class="pill move" data-act="hint" data-a="review">${GLYPH.triangle}
      ${esc(clipLabel())} &middot; ${fmtSize(clipBytes())}</div></div>`;
  } else if (S.marked.size) {
    hints += `<div class="hint-right"><div class="pill" data-act="hint" data-a="review">${GLYPH.triangle}
      ${esc(tn(S.marked.size, '{n} selected · {size}', '{n} selected · {size}', { size: fmtSize(markedBytes()) }))} &nbsp; ${esc(t('Review'))}</div></div>`;
  } else {
    // A locked row in focus says why it has a lock instead.
    const lock = S.mfocus === -1 ? lockReason(focusedItem()) : null;
    hints += `<div class="hint-right muted">${glyphText(lock ? t(lock[0]) : t('Press Square to select items to delete or move'))}</div>`;
  }
  return [h, hints];
}

// The waiting items' pill: what Triangle does with them, and the storage they
// come from when it is another one.
function clipLabel() {
  const n = S.clip.length, move = S.clipMode === 'move';
  const from = S.clipFrom && S.storage && S.clipFrom.path !== S.storage.path ? { drive: ts(S.clipFrom.name) } : null;
  if (pasteFolder()) {
    if (move) return from ? tn(n, 'Move {n} Item Here from {drive}', 'Move {n} Items Here from {drive}', from) : tn(n, 'Move {n} Item Here', 'Move {n} Items Here');
    return from ? tn(n, 'Paste {n} Item Here from {drive}', 'Paste {n} Items Here from {drive}', from) : tn(n, 'Paste {n} Item Here', 'Paste {n} Items Here');
  }
  if (move) {
    return from ? tn(n, '{n} waiting · open a folder to move from {drive}', '{n} waiting · open a folder to move from {drive}', from)
                : tn(n, '{n} waiting · open a folder to move', '{n} waiting · open a folder to move');
  }
  return from ? tn(n, '{n} waiting · open a folder to paste from {drive}', '{n} waiting · open a folder to paste from {drive}', from)
              : tn(n, '{n} waiting · open a folder to paste', '{n} waiting · open a folder to paste');
}

// A folder's name, as shown; the scanned root and a game folder go by friendlier names.
function nodeName(n) {
  if (n.id === S.rootId) return ts((S.storage || {}).name) || n.name;
  if (isGamesTab() && S.gpart && n.id === S.gpart.id) return itemName(S.gpart);
  return itemName(n);
}

// Where a folder sits, as breadcrumb parts from the top down; the last is the folder itself.
function folderCrumbs(n) {
  if (!isGamesTab()) {
    return n.crumbs.map((c, i) => {
      // A game's folder above: its name, the title ID after it. The folder itself is named under the path.
      const last = i === n.crumbs.length - 1;
      const label = i === 0 ? esc(ts((S.storage || {}).name) || c.name)
        : c.title && !last ? `${esc(c.title)} <span class="tid">${esc(c.name)}</span>` : esc(c.name);
      return last ? label : `<span data-act="crumb" data-i="${c.id}">${label}</span>`;
    });
  }
  // A game's folder: Games > game > the folder's own crumbs from the game folder down.
  const cr = n.crumbs.slice(Math.max(0, n.crumbs.findIndex((c) => c.id === S.gpart.id)));
  return [`<span data-act="gcrumb">${esc(tabWord(t('Games'), t('Apps')))}</span>`, `<span data-act="gpcrumb">${esc((S.game || {}).name || "")}</span>`]
    .concat(cr.map((c, i) => {
      const label = esc(i === 0 ? itemName(S.gpart) : c.name);
      return i === cr.length - 1 ? label : `<span data-act="gncrumb" data-i="${c.id}">${label}</span>`;
    }));
}

// The path, on its own line above the panel across most of the screen, and
// the list title: the current place with the size and file count. At the top
// level the title alone says where you are. A path too long for the line is
// cut from the left, so the nearest parents stay readable.
function crumbTitle(parts, tid, meta) {
  const cur = parts[parts.length - 1];
  let h = '';
  if (parts.length > 1) {
    const sep = '<i class="sep">&rsaquo;</i>';
    h = `<div class="abs pathline"><span class="up"><span>${parts.slice(0, -1).join(sep)}${sep}</span></span><b>${cur}</b></div>`;
  }
  const tidHtml = tid ? `<span class="tid">${esc(tid)}</span>` : '';
  return h + `<div class="abs ptrow"><div class="crumbs"><b>${cur.replace(/<[^>]*>/g, '')}</b>${tidHtml}</div>
    <div class="meta" role="status">${meta}</div></div>`;
}

// A scanned folder's contents: Folders tab, or a game's folder in the Games tab.
function folderPanel(n, fk, sk) {
  const last = n.offset + n.children.length;
  const count = paged(n) ? t('{from}–{to} of {total} items', { from: fmtCount(n.offset + 1), to: fmtCount(last), total: fmtCount(n.total) })
    : tn(n.files, '{n} file', '{n} files');
  let h = crumbTitle(folderCrumbs(n), n.title, `${fmtSize(n.size)} &middot; ${esc(count)}${sortMeta(paged(n) ? n.sort : S.sort)}`);
  h += wrapRows(n.children, fk, sk, VIS, (x, i) => row(x, i, S.mfocus === -1 && i === S[fk], 0, n.size), `${sk}:${n.path}:${n.offset}`, false);
  if (!n.children.length) h += `<div class="abs empty">${esc(t('Empty folder'))}</div>`;
  h += scrollbar(n.offset + S[sk], n.total);
  buildChart(n);
  return h;
}

// Clean Up: likely leftovers, safe first. The chart shows them on the drive.
function renderCleanup() {
  const counting = S.cstate !== 'ready';
  // At the top right, once there is a list: these are guesses, and deleting is the user's call.
  const meta = S.clean.length ? `<span class="risk">${esc(t('Best guesses only: delete at your own risk'))}</span>`
    : counting ? esc(t('Looking for leftovers…')) : '';
  let h = `<div class="abs panel-title">${esc(t('Clean Up'))}</div><div class="abs panel-meta">${meta}</div>`;
  h += listRows(S.clean, S.cscroll, CVIS, (x, i) => cleanRow(x, i, S.mfocus === -1 && i === S.cfocus));
  if (!S.clean.length) {
    h += `<div class="abs empty">${counting ? esc(t('Looking for leftovers…')) : `${esc(t('No leftovers found on this storage'))}<div class="empty-sub">${esc(t('Looked for installers of installed games, unfinished transfers, logs over 10 MB, crash dumps, and updates, add-ons and downloads of games that are gone.'))}</div>`}</div>`;
  }
  h += scrollbar(S.cscroll, S.clean.length, CVIS);
  if (S.clean.length) {
    buildChart({ id: -3, size: S.clean.reduce((t, x) => t + x.size, 0),
                 rings: S.clean.map((x) => ({ id: x.id, name: x.name, title: x.title, size: x.size })) }, true);
  } else {
    chart.el = null;
    chart.key = '';
  }
  return h;
}

// All games together: the Games tab's chart root.
function gamesRoot() {
  let size = 0, files = 0;
  for (const g of S.gameList) { size += g.size; files += g.files; }
  return { id: 'games', cid: 'games', name: tabWord(t('All Games'), t('All Apps')), size, files };
}

function renderGames() {
  let h;
  const g = S.game;
  if (g) {
    h = crumbTitle([`<span data-act="gcrumb">${esc(tabWord(t('Games'), t('Apps')))}</span>`, esc(g.name)], g.sub,
      `${fmtSize(g.size)} &middot; ${esc(tn(g.files, '{n} file', '{n} files'))}`);
    h += listRows(g.parts, S.pscroll, PVIS, (x, i) => row(x, i, S.mfocus === -1 && i === S.pfocus, 4, g.size)) + scrollbar(S.pscroll, g.parts.length, PVIS);
    buildChart({ id: g.cid, size: g.size, rings: g.parts.map((p) => ({ id: p.cid, name: p.name, cat: true, title: g.name, size: p.size, dir: true })) });
    return h;
  }
  const all = gamesRoot();
  const counting = S.games === 'counting';
  const n = S.gameList.length;
  h = `<div class="abs panel-title">${esc(tabWord(t('Games'), t('Apps')))}</div>
    <div class="abs panel-meta">${counting ? esc(t('Counting…'))
      : `${esc(tabWord(tn(n, '{n} game', '{n} games'), tn(n, '{n} app', '{n} apps')))} &middot; ${fmtSize(all.size)}${sortMeta()}`}</div>`;
  h += listRows(S.gameList, S.gscroll, GVIS, (x, i) => row(x, i, S.mfocus === -1 && i === S.gfocus, 3, all.size)) + scrollbar(S.gscroll, S.gameList.length, GVIS);
  if (!S.gameList.length) h += `<div class="abs empty">${esc(counting ? t('Counting data on all storages…') : tabWord(t('No games found'), t('No apps found')))}</div>`;
  if (S.gameList.length) {
    buildChart({ id: 'games', size: all.size, rings: S.gameList.map((x) => ({
      id: x.cid, name: x.name, title: x.sub, size: x.size, dir: true,
      kids: x.parts.map((p) => ({ id: p.cid, name: p.name, cat: true, title: x.name, size: p.size, dir: true })) })) });
  } else {
    chart.el = null;
    chart.key = '';
  }
  return h;
}

function renderReview() {
  const st = S.storage || {};
  const list = markedList();
  let h = header(t('Review & Clean'), ts(st.name || '') + ' · ' + (st.path || ''), false) +
    `<div class="abs panel"></div><div class="abs summary"></div>
    <div class="abs panel-title">${esc(t('Selected Items'))}</div>
    <div class="abs panel-meta">${esc(tn(list.length, '{n} item', '{n} items'))}</div>`;
  h += listRows(list, S.rscroll, RVIS, (x, i) => row(x, i, S.rbtn < 0 && i === S.rfocus, 2, 0), false) + scrollbar(S.rscroll, list.length, RVIS, true);

  const bytes = markedBytes();
  // Only what is on this storage frees space on it: game folders on other
  // drives (no id in the scanned tree) free theirs.
  const here = list.reduce((b, m) => b + (typeof m.id === 'number' ? m.size : 0), 0);
  // A game being uninstalled takes its update, add-ons and home screen info
  // with it: their own warnings (about deleting only part of a game) are moot.
  let files = 0;
  const gone = new Set(list.map((m) => m.uninstall).filter(Boolean));
  const warns = [];
  for (const m of list) {
    files += m.files;
    const moot = !m.uninstall && m.removedWith && gone.has(m.removedWith);
    if (m.warn && !moot && !warns.includes(m.warn)) warns.push(m.warn);
  }
  if (list.some((m) => m.save)) warns.unshift(t('Game saves are selected: they will be deleted for good.'));
  h += `<div class="abs sum-big">${fmtSize(bytes)}</div>
    <div class="abs sum-label">${esc(t('will be freed'))}</div>
    <div class="abs sum-count">${esc(tn(list.length, '{n} item', '{n} items'))} &middot; ${esc(tn(files, '{n} file', '{n} files'))}</div>`;
  if (st.total) {
    const now = 1 - st.free / st.total, after = Math.max(0, now - here / st.total);
    h += `<div class="abs sum-space">${esc(t('Storage After Cleanup'))}
      <div class="bar"><i class="now" style="width:${(now * 100).toFixed(1)}%"></i><i class="after" style="width:${(after * 100).toFixed(1)}%"></i></div>
      <div class="row2"><b>${esc(t('{size} available', { size: fmtSize(st.free + here) }))}</b><span>${esc(t('now {size}', { size: fmtSize(st.free) }))}</span></div></div>`;
  }
  // The payload's warnings in the language shown (the saves one is this page's own, translated above).
  if (warns.length) h += `<div class="abs warns">${warns.map((w) => `<div>${esc(ts(w))}</div>`).join('')}</div>`;
  const rb = (b, cls, label, glyph) =>
    `<div class="abs rbtn ${cls}${S.rbtn === b ? ' focus' : ''}" data-act="rbtn" data-i="${b}">${glyph || ''}<span>${esc(label)}</span></div>`;
  h += rb(RBTN.cut, 'cutbtn', t('Cut')) + rb(RBTN.move, 'movebtn', t('Move To…')) + rb(RBTN.clear, 'clearbtn', t('Clear')) +
       rb(RBTN.del, 'delbtn', t('Delete Permanently'), GLYPH.triangle);
  return [h, hint('cross', S.rbtn < 0 ? t('Show') : t('Choose'), 'confirm') + hint('circle', t('Back'), 'back') +
             hint('square', t('Unselect'), 'mark') + hint('triangle', t('Delete'), 'review') + hint('dpad', t('navigate|Move'))];
}

function renderDialog() {
  dialogs.render();
}

// One release's notes, from the Markdown written on GitHub, read line by line:
// "#" headings, "- " lists (a line indented under an item continues it),
// paragraphs, **bold**, `code` and [links] (as text).
function noteHtml(n) {
  const inline = (t) => esc(t)
    .replace(/\*\*(.+?)\*\*/g, '<b>$1</b>')
    .replace(/`([^`]+)`/g, '<code>$1</code>')
    .replace(/\[([^\]]+)\]\([^)]*\)/g, '$1');
  let h = '', items = null, para = null;
  const flush = () => {
    if (items) h += `<ul>${items.map((x) => `<li>${inline(x)}</li>`).join('')}</ul>`;
    if (para) h += `<p>${inline(para.join(' '))}</p>`;
    items = para = null;
  };
  for (const raw of (n.body || '').replace(/\r/g, '').split('\n')) {
    const l = raw.trimEnd(), head = /^\s*(#{1,6})\s+(.*)$/.exec(l), item = /^\s*[-*+] +(.*)$/.exec(l);
    if (!l.trim() || /^\s*([-*_])(\s*\1){2,}$/.test(l)) flush();
    else if (head) {
      // "#" and "##" are sections, deeper ones their parts.
      const tag = head[1].length > 2 ? 'h5' : 'h4';
      flush();
      h += `<${tag}>${inline(head[2].replace(/\s+#+$/, ''))}</${tag}>`;
    }
    else if (item) { if (para) flush(); (items = items || []).push(item[1]); }
    else if (items && /^\s{2,}\S/.test(l)) items[items.length - 1] += ' ' + l.trim();
    else { if (items) flush(); (para = para || []).push(l.trim()); }
  }
  flush();
  return `<div class="note"><h3>v${esc(n.version)}</h3>${h}</div>`;
}

// Settings screen: a card per setting, laid out like the storage cards on home.
function renderSettings() {
  const list = shownSettings();
  S.sfocus = Math.min(S.sfocus, list.length - 1);  // the password card went with Remote Management
  const card = (d, i) => {
    const locked = d.locked && d.locked();
    const v = settings[d.key], on = S.sfocus === i, sw = !locked && (d.invert ? !v : v);
    const desc = typeof d.desc === 'function' ? d.desc(v) : t(d.desc);
    const addr = d.addr && d.addr(v);
    const text = `<div class="stext"><div class="name">${esc(t(d.label))}</div><div class="desc">${esc(desc)}</div>${
      addr ? `<div class="addr">${esc(addr)}</div>` : ''}</div>`;
    if (d.kind === 'switch') {
      return `<div class="card set switch${on ? ' focus' : ''}${locked ? ' locked' : ''}" data-act="scard" data-i="${i}">${text}
        <div class="sw-state">${esc(sw ? t('On') : t('Off'))}</div><div class="sw${sw ? ' on' : ''}" data-slide="sw-${d.key}"><i></i></div></div>`;
    }
    const part = (p, label, cls) => `<div class="sbtn${cls}${on && S.spart === p ? ' focus' : ''}"
      data-act="spart" data-i="${i}" data-p="${p}">${label}</div>`;
    const k = d.values.indexOf(v);
    const ctl = d.kind === 'list' ? part(0, langFlag(v) + `<span>${esc(d.show(v))}</span>`, ' list')
      : d.kind === 'choice'
      ? d.values.map((x, p) => part(p, esc(d.show(x)), x === v ? ' sel' : '')).join('')
      : part(0, '&minus;', ' step' + (k <= 0 ? ' off' : '')) + `<div class="sval">${esc(d.show(v))}</div>` +
        part(1, '+', ' step' + (k >= d.values.length - 1 ? ' off' : ''));
    return `<div class="card set${on ? ' focus' : ''}" data-act="scard" data-i="${i}">${text}<div class="sctl">${ctl}</div></div>`;
  };
  // Sections as on home: a title, then its cards.
  const sections = SET_SECTIONS.map(([key, title]) => {
    const cards = list.map((d, i) => ((d.section || 'display') === key ? card(d, i) : '')).join('');
    const icon = key === 'danger' ? ICON.warn : '';  // after the title: these settings can lose data
    return cards ? `<div class="group-title">${esc(t(title))}${icon}</div><div class="grid">${cards}</div>` : '';
  }).join('');
  const h = `<div class="abs home-title">${esc(t('Settings'))}</div>
    <div class="abs cards set-cards">${sections}</div>`;
  const d = list[S.sfocus];
  const verb = !d || (d.key === 'password' && settings.password) ? t('Change') : d.kind === 'switch' ? t('Turn On / Off') : d.kind === 'choice' || d.kind === 'list' ? t('Choose')
    : S.spart ? t('Bigger') : t('Smaller');
  return [h, hint('cross', verb, 'confirm') + hint('circle', t('Back'), 'back') + hint('dpad', t('navigate|Move'))];
}

function aboutHtml(d) {
  const ver = appVersion ? `<span class="ver">v${esc(appVersion)}</span>` : '';
  // Values without a link are names or N_ text (the license): t() leaves a name as it is.
  const rows = ABOUT.map(([k, v, href]) => `<div class="k">${esc(t(k))}</div><div class="v">${
    href ? `<a href="${esc(href)}" target="_blank" rel="noopener">${esc(v)}</a>` : esc(t(v))}</div>`).join('');
  const btn = (i) =>
    `<div class="btn${d.focus === i ? ' focus' : ''}" data-act="dlg" data-i="${i}"><span>${esc(d.buttons[i])}</span></div>`;
  return `<div class="dlg about"><h2>${esc(d.title)}${ver}</h2>
    <p class="tagline">${esc(t('See what fills your PS5 storage and free up space safely.'))}</p>
    <div class="about-grid">${rows}</div>
    <div class="btns">${btn(0)}${btn(1)}</div></div>`;
}

function supportHtml(d) {
  // Align the panel with the button even when Update or Log Out is present.
  const button = $('.home-btn .heart').parentNode;
  const right = 140 + button.parentNode.offsetWidth - button.offsetLeft - button.offsetWidth;
  return `<div class="dlg support" style="right:${right}px">${supportQr(d)}
    <p>${esc(t('This app is free. If you like it, scan to support it.'))}</p>
    <a class="btn support-link focus" data-act="dlg" data-i="0" href="${esc(SUPPORT.url)}"
       target="_blank" rel="noopener"><span>${esc(d.buttons[0])}</span></a></div>`;
}

// ================================================================ status bar

// Version, and the address another device on the network can open.
async function loadInfo() {
  let info;
  try { info = await api('/api/info'); } catch (e) { return; }
  appVersion = info.version || '';
  serverInfo = info;
  settings.remote = info.remote === true;
  settings.password = !!info.password;
  renderStatus();
  if (S.screen === 'settings') render();
}

let serverInfo = null;  // last /api/info

// The address other devices on the network open, once /api/info answered.
function remoteUrl() {
  const info = serverInfo;
  if (!info) return '';
  const host = info.ip || (LOCAL ? '' : location.hostname);
  return `http://${host || '<PS5 IP>'}:${info.port || location.port}/`;
}

// When a development build was made, in the viewer's time zone and the
// language shown, in Latin digits like every number (9 Dec 2026, 13:10). The
// browser's region (en-GB) when it speaks the language shown, so English is
// not always written the US way. The PS5 browser's Intl has no time zone
// (Etc/Unknown) and writes UTC, while Date knows the offset: shift by it and
// write that as UTC.
function fmtBuilt(iso) {
  const d = new Date(iso);
  const local = new Date(d.getTime() - d.getTimezoneOffset() * 60000);
  const nav = navigator.language || '';
  const locale = nav.split('-')[0] === LANG.split('-')[0] ? nav : LANG;
  try {
    return local.toLocaleString(locale + '-u-nu-latn', { dateStyle: 'medium', timeStyle: 'short', timeZone: 'UTC' });
  } catch (e) {
    return d.toLocaleString();
  }
}

function renderStatus() {
  const info = serverInfo;
  if (!info) return;
  // The PS5 tile opens 127.0.0.1; any other device already is "in a browser".
  const remote = settings.remote ? `<b>${esc(remoteUrl())}</b>` : `<b>${esc(t('Off'))}</b>`;
  // The address goes into the translated line already escaped, in bold.
  // Development builds only: a release reply has no `built`.
  const built = info.built ? ` · ${esc(t('Built {time}', { time: fmtBuilt(info.built) }))}` : '';
  $('#statusbar').innerHTML = `<span><b>v${esc(info.version)}</b>${built}</span>` +
    (LOCAL ? `<span>${esc(t('Remote Management: {address}')).replace('{address}', remote)}</span>` : '') +
    (LOCAL && settings.remote && info.password
      ? `<span>${esc(t('Password: {password}')).replace('{password}', `<b>${esc(info.password)}</b>`)}</span>` : '');
}

// ================================================================ layout + start

// Fits the 1920x1080 stage in the window, centred. The windowed PS5 browser
// gives the page only 1540x700, so the stage shrinks to 65% and its text looks
// soft; only full screen makes it sharp. CSS zoom and whole-pixel offsets look
// the same on the console, so the simpler transform stays.
function fit() {
  const k = Math.min(window.innerWidth / 1920, window.innerHeight / 1080);
  $('#stage').style.transform =
    `translate(${(window.innerWidth - 1920 * k) / 2}px, ${(window.innerHeight - 1080 * k) / 2}px) scale(${k})`;
}
window.addEventListener('resize', fit);

// The first screen is drawn once, with everything it shows already loaded:
// drawing home first and filling it in as answers came made the screen blink.
async function start() {
  // The language last shown here, for the offline screen; the setting once it is read.
  await setLang(cachedLang() || resolveLang('auto'));
  if (!(await reachServer())) return;
  const status = api('/api/status').catch(() => null);  // the server just started
  const report = api('/api/report/status').catch(() => null);  // none
  await Promise.all([loadSettings(), loadStorages(), loadInfo()]);
  await applyLang();
  applySettings();
  fit();
  applyFullscreen(true);
  checkUpdateNow();
  const st = await status;
  const rep = await report;
  if (rep && (rep.state === 'scanning' || rep.state === 'games')) {
    S.reportBack = 'home';
    S.screen = 'reporting';
    S.scan = rep;
    render();
    pollReport();
    return;
  }
  // Reopening the tile resumes where you were.
  if (st && st.phase === 'scanning') {
    S.storage = st.storage;
    S.screen = 'scanning';
    S.scan = st;
    render();
    pollScan();
  } else if (st && st.phase === 'deleting') {
    S.storage = st.storage;
    S.screen = 'deleting';
    S.scan = st;
    render();
    pollDelete(st.result.seq);
  } else if (st && st.phase === 'moving') {
    S.storage = st.storage;
    S.screen = 'moving';
    S.scan = st;
    render();
    pollMove(st.result.seq);
  } else if (st && st.phase === 'ready' && st.root != null) {
    // Files may have changed while the app was closed: rescan, same folder.
    S.storage = st.storage;
    let place = loadPlace();
    if (!place || place.storage !== st.storage.path) place = { storage: st.storage.path, path: '', tab: 0, focus: '' };
    if (!(await refreshScan(place))) await enterBrowse(st, place);
  } else {
    render();
  }
}
// The page came from the application cache and nobody answers: the payload is
// not running (or, on another device, Remote Management is off). Say so, and
// reload once it answers.
async function reachServer() {
  try { await api('/api/info'); return true; } catch (e) {
    if (e.status === 401) { needPassword(); return false; }
    S.offline = e.status === 403 ? 'remote' : 'down';
  }
  S.screen = 'offline';
  fit();
  render();
  for (;;) {
    await new Promise((r) => setTimeout(r, 2000));
    try { await api('/api/info'); location.reload(); return false; } catch (e) { /* still down */ }
  }
}

function renderOffline() {
  const [title, line] = S.offline === 'remote'
    ? [t('Remote Management is off'), t('Turn it on in Disk Space Analyzer on the PS5: Settings, Remote Management.')]
    : [t('Disk Space Analyzer is not running'), t('Start it from your payload manager, or send disk-space-analyzer.elf to the ELF loader on your PS5 (port 9021).')];
  if (S.offline === 'password') return ['', ''];  // the dialog asks for it
  return [`<div class="abs offline"><div class="face">:(</div><h2>${esc(title)}</h2><p>${esc(line)}</p></div>`,
          `<div class="muted">${esc(t('This screen opens the app by itself once it starts.'))}</div>`];
}

// A new version's files arrived in the application cache: load them.
if (window.applicationCache) window.applicationCache.addEventListener('updateready', () => location.reload());

// After start: resuming a drive closes any dialog open by then.
start().finally(() => {
  if (!document.documentElement.dataset.ready) render();  // start failed: show home anyway
  askFullscreen();
});
