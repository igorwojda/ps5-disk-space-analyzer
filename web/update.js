// Disk Space Analyzer web UI: self update (loaded before app.js, shares its
// globals: S, api, render, showDialog, $, esc).
//
// The server (src/update/) asks Payload Manager for a newer version. Only a
// copy Payload Manager installed from a catalog gets updates: Payload Manager
// stores the new version and starts it, so autoload starts the new one too.
// Home shows an Update card (also first in the Options menu). While the update
// runs, the updating screen shows a spinning circle; the new copy replaces this
// one and the page reloads. A copy Payload Manager cannot update gets a
// yellow Update button on home instead, telling how to get updates.
'use strict';

// A newer version. The server checks when asked and keeps the answer.
const updateReady = () => !!S.update && (S.update.state === 'available' || S.update.state === 'failed');
// Payload Manager answered but did not install this copy from its catalog, so
// it gets no updates: home shows the yellow Update button.
const updatesOff = () => !!S.update && !!S.update.unmanaged;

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
      const was = updateReady() ? S.update.latest : '', off = updatesOff();
      if (u.state !== 'checking') S.update = u;
      // The Update button is first in its row: keep the same button focused.
      if (updatesOff() !== off && S.hfocus === -3) S.hbtn = Math.max(0, S.hbtn + (off ? -1 : 1));
      if (((updateReady() ? S.update.latest : '') !== was || updatesOff() !== off) && S.screen === 'home') render();
      if (!u.checking && u.state !== 'checking') return;
      await new Promise((r) => setTimeout(r, 1500));
    }
  } finally {
    updateLoading = false;
  }
}

// About's Check for updates: always asks Payload Manager for a fresh catalog,
// then tells what it found.
async function checkUpdateManually() {
  const wait = { title: 'Checking for updates…', lines: ['Asking Payload Manager for the latest version.'], buttons: ['Close'] };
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
  if (u.unmanaged) askInstallFromCatalog();
  else if (updateReady()) askUpdate();
  else if (u.state === 'none' && !u.reachable) showDialog({ title: 'Could not check for updates', lines: ['Payload Manager did not answer. Is it running?'] });
  else if (u.state === 'none') showDialog({ title: 'No update', lines: [`v${u.current} is the latest version.`] });
  else showDialog({ title: 'Could not check for updates', lines: [u.error || 'Try again in a moment.'] });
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
    title: `Update to v${u.latest}?`,
    lines: ['Payload Manager installs the new version, and it starts in place of this one.'],
    notes: u.notes || [], noteScroll: 0,
    buttons: ['Not now', 'Update'], cancel: 0, focus: 1,
    onChoose: (i) => { if (i === 1) runUpdate(); },
  });
}

// Home's yellow Update button (updatesOff): tells how to get updates.
function askInstallFromCatalog() {
  showDialog({
    title: 'Update',
    lines: ['In-app updates are disabled. To enable them, install the **Disk Space Analyzer** payload from the Payload Manager catalog.'],
    link: ['github.com/itsPLK/ps5-payload-manager', 'https://github.com/itsPLK/ps5-payload-manager'],
  });
}

async function runUpdate() {
  try { await api('/api/update/install', 'POST'); } catch (e) {
    showDialog({ title: 'Could not update', lines: [e.message] });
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
      showDialog({ title: 'Update failed', lines: [u.error || 'Unknown error', 'You can try again, or update the app in Payload Manager.'] });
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
  showDialog({ title: 'The new version did not start', lines: ['Start Disk Space Analyzer from Payload Manager.'] });
}

const updateTitle = (u) => `Updating to v${u.latest || ''}…`;

function updateStep(u) {
  const step = u.state === 'downloading' ? 'Payload Manager is downloading the new version'
    : u.state === 'installing' ? 'Starting the new version' : 'Restarting';
  return `${step}…`;
}

// One spinning circle for the whole update: download, install and restart.
function renderUpdating() {
  const u = S.update || {};
  const h = `<div class="abs spinner"></div>
    <div class="abs big-label update-title">${esc(updateTitle(u))}</div>
    <div class="abs mid-label update-step">${esc(updateStep(u))}</div>`;
  return [h, '<div class="muted">The app reopens by itself in a few seconds.</div>'];
}
