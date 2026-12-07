// Disk Space Analyzer web UI: self update (loaded before app.js, shares its
// globals: S, api, render, showDialog, $, esc).
//
// The server (src/update/) asks Payload Manager for a newer version. Only a
// copy Payload Manager installed from a catalog gets updates: Payload Manager
// stores the new version and starts it, so autoload starts the new one too.
// Home shows a green Update button in the top right corner (also first in the
// Options menu). While the update
// runs, the updating screen shows a spinning circle; the new copy replaces this
// one and the page reloads. When Payload Manager runs but cannot update this
// copy (API off, too old, or not installed from its catalog), home shows a
// yellow Update button instead, telling why and how to get updates.
'use strict';

// A newer version. The server checks when asked and keeps the answer.
const updateReady = () => !!S.update && (S.update.state === 'available' || S.update.state === 'failed');
// Payload Manager runs but cannot update this copy: its API is off, it is too
// old, or it did not install this copy from its catalog. Home shows the yellow
// Update button. Not when it is not running: the app may be used without it.
const updatesOff = (u = S.update) => !!u && (!!u.unmanaged || u.pldmgr === 'off' || u.pldmgr === 'no_api');

// Asks for a fresh check (the server skips it when the last one is under a
// minute old) and follows it until it ends. A known update stays shown meanwhile.
let updateLoading = false;
async function loadUpdate() {
  if (updateLoading) return;
  updateLoading = true;
  try {
    let path = '/api/update?check=1';
    for (let i = 0; i < 40; i++) {
      let u;
      try { u = await api(path); } catch (e) { return; }
      path = '/api/update';
      if (S.screen === 'updating') return;
      const was = updateReady() ? S.update.latest : '', off = updatesOff(), btn = updateReady() || off;
      if (u.state !== 'checking') S.update = u;
      // The Update button is first in its row: keep the same button focused.
      if ((updateReady() || updatesOff()) !== btn && S.hfocus === -3) S.hbtn = Math.max(0, S.hbtn + (btn ? -1 : 1));
      if (((updateReady() ? S.update.latest : '') !== was || updatesOff() !== off) && S.screen === 'home') render();
      if (!u.checking && u.state !== 'checking') return;
      await new Promise((r) => setTimeout(r, 1500));
    }
  } finally {
    updateLoading = false;
  }
}

// Why Payload Manager could not be asked (the server's `pldmgr`).
// In English: translated where shown.
const PLDMGR_TEXT = {
  down: N_('Payload Manager did not answer. Is it running?'),
  off: N_('Payload Manager\'s API is turned off. Turn it on in Payload Manager\'s settings.'),
  no_api: N_('This Payload Manager version cannot update apps. Update Payload Manager.'),
};

// About's Check for Updates: always asks Payload Manager for a fresh catalog,
// then tells what it found.
async function checkUpdateManually() {
  const wait = { title: t('Checking for updates…'), lines: [t('Asking Payload Manager for the latest version.')], buttons: [t('Close')] };
  showDialog(wait);
  const d = S.dialog;
  let u, path = '/api/update?check=manual';
  try {
    for (let i = 0; i < 80; i++) {
      u = await api(path);
      path = '/api/update';
      if (!u.checking && u.state !== 'checking') break;
      await new Promise((r) => setTimeout(r, 1500));
    }
  } catch (e) {
    u = { state: 'error', error: e.message };
  }
  if (u.state !== 'error' && u.state !== 'checking') S.update = u;
  if (S.screen === 'home') render();
  if (S.dialog !== d) return;  // closed while checking
  if (updatesOff(u)) explainUpdatesOff(u);
  else if (updateReady()) askUpdate();
  else if (u.state === 'none' && u.pldmgr !== 'ok') showDialog({ title: t('Could not check for updates'), lines: [t(PLDMGR_TEXT[u.pldmgr] || PLDMGR_TEXT.down)] });
  else if (u.state === 'none') showDialog({ title: t('No update'), lines: [t('v{version} is the latest version.', { version: u.current })] });
  else showDialog({ title: t('Could not check for updates'), lines: [u.error ? ts(u.error) : t('Try again in a moment.')] });
}

// Check again each time the app is brought back (PS button, then the app).
let updateAsked = 0;
function checkUpdateNow() {
  updateAsked = Date.now();
  loadUpdate();
}
function updateOnRestore() {
  if (document.visibilityState === 'hidden' || Date.now() - updateAsked < 5000) return;
  checkUpdateNow();
}
document.addEventListener('visibilitychange', updateOnRestore);
window.addEventListener('focus', updateOnRestore);
window.addEventListener('pageshow', (e) => { if (e.persisted) updateOnRestore(); });

function askUpdate() {
  const u = S.update;
  showDialog({
    title: t('Update to v{version}?', { version: u.latest }),
    lines: [t('Payload Manager will install the new version and start it.')],
    notes: u.notes || [], noteScroll: 0,  // from GitHub, as written
    buttons: [t('Not Now'), t('verb|Update')], cancel: 0, focus: 1,
    onChoose: (i) => { if (i === 1) runUpdate(); },
  });
}

// Home's yellow Update button (updatesOff): tells why there are no updates and
// how to get them.
function explainUpdatesOff(u = S.update) {
  const how = u && (u.pldmgr === 'off' || u.pldmgr === 'no_api') ? t(PLDMGR_TEXT[u.pldmgr])
    : t('To enable them, install the **Disk Space Analyzer** payload from the Payload Manager catalog.');
  showDialog({
    title: t('verb|Update'),
    lines: [t('In-app updates are disabled.'), how],
    link: ['github.com/itsPLK/ps5-payload-manager', 'https://github.com/itsPLK/ps5-payload-manager'],
  });
}

async function runUpdate() {
  try { await api('/api/update/install', 'POST'); } catch (e) {
    showDialog({ title: t('Could not update'), lines: [ts(e.message)] });
    return;
  }
  S.update = Object.assign({}, S.update, { state: 'downloading', got: 0, error: '' });
  S.screen = 'updating';
  render();
  pollUpdate();
}

async function pollUpdate() {
  for (;;) {
    await new Promise((r) => setTimeout(r, 400));
    let u;
    // No answer: the new version has already stopped this one.
    try { u = await api('/api/update'); } catch (e) { u = Object.assign({}, S.update, { state: 'restarting' }); }
    S.update = u;
    if (u.state === 'failed') {
      S.screen = 'home';
      showDialog({ title: t('Update failed'), lines: [u.error ? ts(u.error) : t('Unknown error'), t('You can try again, or update the app in Payload Manager.')] });
      return;
    }
    // Only the text changes: a full render would restart the spinner.
    const step = S.screen === 'updating' && $('#main .update-step');
    if (step) {
      step.textContent = updateStep(u);
      $('#main .update-title').textContent = updateTitle(u);
    } else {
      render();
    }
    if (u.state === 'restarting') { waitForRestart(u.current); return; }
  }
}

// Reload once the new version answers in place of the old one.
async function waitForRestart(old) {
  const t0 = Date.now();
  while (Date.now() - t0 < 60000) {
    await new Promise((r) => setTimeout(r, 1000));
    try {
      const info = await api('/api/info');
      if (info.version !== old) { location.reload(); return; }
    } catch (e) { /* restarting */ }
  }
  S.screen = 'home';
  showDialog({ title: t('The new version did not start'), lines: [t('Start Disk Space Analyzer from Payload Manager.')] });
}

const updateTitle = (u) => (u.latest ? t('Updating to v{version}…', { version: u.latest }) : t('Updating…'));

function updateStep(u) {
  return u.state === 'downloading' ? t('Payload Manager is downloading the new version…')
    : u.state === 'installing' ? t('Starting the new version…') : t('Restarting…');
}

// One spinning circle for the whole update: download, install and restart.
function renderUpdating() {
  const u = S.update || {};
  const h = `<div class="abs spinner"></div>
    <div class="abs big-label update-title">${esc(updateTitle(u))}</div>
    <div class="abs mid-label update-step">${esc(updateStep(u))}</div>`;
  return [h, `<div class="muted">${esc(t('The app reopens by itself in a few seconds.'))}</div>`];
}
