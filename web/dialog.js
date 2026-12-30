// A dialog for a web UI driven by the PS5 controller, reusable as it is.
//
// The dialog is data: show({title, lines, buttons, ...}) draws it into one box
// element over the screen, the controller moves its focus, and onChoose gets
// the button picked. It knows nothing of the app around it: the app passes its
// texts, glyphs and redraw in createDialogs(options) and sends it the
// controller's actions.
//
//   const dialogs = createDialogs({ box, render, esc, format, ... });
//   dialogs.show({ title: 'Delete 3 files?', buttons: ['Delete', 'Cancel'], cancel: 1, hold: 0,
//                  danger: true, onChoose: (i) => { if (i === 0) del(); } });
//   in the app's input:   if (dialogs.current) { dialogs.input(action); return; }
//   pointer over a button: if (dialogs.focus(i)) render();
//   in the app's render:  dialogs.render();   hints bar: dialogs.hints()
//   on Cross down / up:   dialogs.crossDown(src) / dialogs.crossUp(src)
//
// A dialog (show's argument; every field but title optional):
//   title, lines       heading and paragraphs (format()ted: glyph names, **bold**)
//   buttons            labels (one OK, text().ok, when left out); cancel: the index Circle picks (0)
//   focus              the button focused first (0); -1 the text field
//   vertical           buttons one under another; cols: N a grid, its first
//                      `lead` buttons each on a row of their own
//   list, narrow       a list of choices; a narrower box
//   current            the index shown with a check (the current choice)
//   icons              markup before each button's label (trusted, not text)
//   hold               the index of a button that needs Cross held for holdMs
//                      to confirm (it fills left to right); danger: in red
//   stay               the index of a button that leaves the dialog open (a link):
//                      onChoose gets it like any other
//   warning, error     a note above the buttons; error: shown red
//   input              {value, placeholder, type, max, lower}: a text field
//                      above the buttons; onChoose reads d.input.value
//   link               [text, href]: a link under the lines
//   notes              items drawn with options.noteHtml in a box Up and Down scroll
//   custom             any truthy value: options.custom(d) draws the whole box
//   onChoose(i, d)     the button picked; not called on dismiss()
//
// A list (vertical or cols, more than two buttons) whose last button only
// closes it shows no such button: the hints bar has Circle for it.
//
// The controller as the PS5 browser delivers it: actions 'up', 'down',
// 'left', 'right', 'pageup', 'pagedown', 'confirm' (Cross) and 'back'
// (Circle). The browser turns a Cross release into a click wherever its
// pointer rests; the dialog asks options.suppressClicks(ms) to drop those.

// options:
//   box()              the element the dialog is drawn into (over the screen)
//   render()           redraws the app (the dialog's open state changed)
//   esc(s), format(s)  escape text; escape and draw glyph names and **bold**
//   hint(glyph, label, action)  one hint of the app's hints bar, as markup
//   pointer()          true while the pointer (mouse, left stick) is in use
//   suppressClicks(ms) drop the browser's clicks for ms
//   holdMs             how long a hold button is held (1200)
//   crossGlyph, check  markup: the Cross glyph on a hold button, the current choice's check
//   text()             the labels, translated: {type, hold, open, choose, ok, select, close,
//                      back, move} for the hints, ok also the button of a dialog given none
//   noteHtml(note)     one of d.notes as markup (optional)
//   custom(d)          the whole box of a custom dialog as markup (optional)
//   slideState(root), playSlides(root, before)  animate the focus moving (optional)
function createDialogs(o) {
  o = Object.assign({ holdMs: 1200, crossGlyph: '', check: '', noteHtml: () => '', custom: () => '' }, o);
  let cur = null;
  let seq = 0;
  let hold = null;
  // After a finished hold, the click the browser makes of the release would
  // land on whatever screen comes next.
  let holdFinished = false;
  // Cross is down now, as a key, a pad button or the mouse press the PS5 makes of it.
  let crossHeld = false;

  function show(d) {
    d = Object.assign({ lines: [], warning: '', buttons: [o.text().ok], cancel: 0, hold: -1, stay: -1, focus: 0, vertical: false }, d);
    d.id = ++seq;
    d.shown = (d.vertical || d.cols) && d.buttons.length > 2 && d.cancel === d.buttons.length - 1 ? d.buttons.length - 1 : d.buttons.length;
    d.focus = Math.min(d.focus, d.shown - 1);
    if (d.focus < 0 && !d.input) d.focus = 0;
    // Opened while Cross is still down (another dialog's button, on keydown):
    // the PS5 turns its release into a click, which would focus the field
    // without the console's keyboard, and then Cross on the field does nothing.
    // That click is dropped. Opened by a click, Cross is already up: nothing
    // to drop, or the next press would be lost.
    if (d.input && !o.pointer() && crossHeld) holdFinished = true;
    cur = d;
    o.render();
  }

  // Closes it; onChoose gets choice (none when choice is null).
  function close(choice) {
    const d = cur;
    cur = null;
    stopHold();
    o.render();
    if (d && d.onChoose && choice != null) d.onChoose(choice, d);
  }

  // Closes it without an answer and without a redraw (the app redraws next).
  function dismiss() {
    cur = null;
    stopHold();
  }

  // The hints bar while it is open: its buttons.
  function hints() {
    const d = cur, n = d.shown, x = o.text();
    const cross = d.focus < 0 ? x.type : d.focus === d.hold ? x.hold : d.focus === d.stay ? x.open : d.vertical || d.cols ? x.choose : n === 1 ? x.ok : x.select;
    const circle = d.custom || d.shown < d.buttons.length ? x.close : x.back;
    return o.hint('cross', cross, 'confirm') + o.hint('circle', circle, 'back') + (n > 1 ? o.hint('dpad', x.move) : '');
  }

  // Its text field, when it has one and the browser's focus is in it.
  function typingField() {
    const el = cur && cur.input ? o.box().querySelector('input') : null;
    return el && document.activeElement === el ? el : null;
  }

  // ---- hold to confirm ----

  function releaseHold() {
    if (!holdFinished) return;
    holdFinished = false;
    o.suppressClicks(400);
  }
  function startHold(src) {
    const d = cur;
    if (!d || d.hold < 0 || d.focus !== d.hold || hold) return;
    hold = { src, t0: performance.now() };
    requestAnimationFrame(tickHold);
  }
  function endHold(src) {
    if (hold && !hold.done && (src == null || hold.src === src)) stopHold();
  }
  function stopHold() {
    hold = null;
    const f = o.box().querySelector('.fill');
    if (f) f.style.width = '0';
  }
  // The danger colour fills the button left to right while Cross is held;
  // a full button picks it.
  function tickHold() {
    if (!hold || hold.done || !cur) return;
    const p = Math.min(1, (performance.now() - hold.t0) / o.holdMs);
    const f = o.box().querySelector('.fill');
    if (f) f.style.width = (p * 100) + '%';
    if (p < 1) { requestAnimationFrame(tickHold); return; }
    hold.done = true;
    holdFinished = true;
    o.suppressClicks(10000);  // until Cross is let go
    const d = cur;
    setTimeout(() => { if (cur === d) close(d.hold); }, 150);  // show it full first
  }

  // Cross went down / up: src 'key', 'pad' or 'ptr', so a key's release does
  // not end a pad's hold.
  function crossDown(src) {
    crossHeld = true;
    startHold(src);
  }
  function crossUp(src) {
    crossHeld = false;
    endHold(src);
    releaseHold();
  }
  // A mouse or touch press: the PS5 browser turns Cross into one wherever its
  // pointer rests, so with the pointer unused a press anywhere holds the
  // focused button.
  function pointerDown(target) {
    crossHeld = true;
    const d = cur;
    if (!d || d.hold < 0) return;
    const el = target.closest && target.closest('[data-act="dlg"]');
    const onHold = el && Number(el.dataset.i) === d.hold;
    // The bottom Cross hint mirrors the focused button, including its hold.
    const confirmHint = target.closest && target.closest('[data-act="hint"][data-a="confirm"]');
    if (onHold || (d.focus === d.hold && (confirmHint || !o.pointer()))) {
      d.focus = d.hold;
      startHold('ptr');
    }
  }

  // The focus to button i (the pointer is over it). True when it moved.
  function focus(i) {
    if (!cur || cur.focus === i) return false;
    cur.focus = i;
    stopHold();
    return true;
  }

  // ---- the controller ----

  function input(a) {
    const d = cur;
    const n = d.shown;
    // Up, Down, L2 and R2 scroll the notes.
    const box = d.notes && d.notes.length ? o.box().querySelector('.notes') : null;
    if (box && !d.vertical && ['up', 'down', 'pageup', 'pagedown'].includes(a)) {
      const step = a === 'up' || a === 'down' ? 80 : box.clientHeight - 60;
      box.scrollTop += a === 'up' || a === 'pageup' ? -step : step;
      d.noteScroll = box.scrollTop;
      return;
    }
    // A text field sits above the buttons: Up goes to it, Down back to the
    // last button, and Cross on it opens the keyboard.
    if (d.input) {
      const el = o.box().querySelector('input');
      if (a === 'up' && d.focus >= 0) { d.focus = -1; o.render(); return; }
      if (a === 'down' && d.focus < 0) { d.focus = n - 1; o.render(); return; }
      if (d.focus < 0 && (a === 'left' || a === 'right')) return;
      if (d.focus < 0 && a === 'confirm') { if (el) { d.typing = true; el.focus(); } return; }
    }
    const prev = d.vertical ? a === 'up' : a === 'left';
    const next = d.vertical ? a === 'down' : a === 'right';
    // A grid (cols): Left and Right go along a row, Up and Down a column. The
    // first `lead` buttons each fill a row of their own above the grid.
    if (d.cols && (a === 'up' || a === 'down')) {
      const lead = d.lead || 0, down = a === 'down';
      let k;
      if (d.focus < lead) k = down ? d.focus + 1 : d.focus - 1;
      else if (!down && d.focus - lead < d.cols) k = lead - 1;
      else k = d.focus + (down ? d.cols : -d.cols);
      if (k >= 0 && k < n) { d.focus = k; o.render(); }
    } else if (prev || next) {
      d.focus = Math.max(0, Math.min(n - 1, d.focus + (next ? 1 : -1)));
      stopHold();
      o.render();
    } else if (a === 'back') {
      close(d.cancel);
    } else if (a === 'confirm' && d.focus === d.stay) {
      // Still open for the click the browser makes of Cross's release: it would pick the button again.
      if (crossHeld) o.suppressClicks(1000);
      if (d.onChoose) d.onChoose(d.focus, d);
    } else if (a === 'confirm' && d.focus !== d.hold) {
      close(d.focus);
    }
  }

  // ---- drawing ----

  function render() {
    const box = o.box();
    const d = cur;
    if (!d) { box.innerHTML = ''; return; }
    if (d.custom) { box.innerHTML = o.custom(d); return; }
    // A dialog with a text field is drawn once: drawing it again would close
    // the console's keyboard. Later renders only move the focus.
    const field = box.querySelector('input');
    if (d.input && field && box.dataset.id === String(d.id)) {
      field.parentNode.classList.toggle('focus', d.focus < 0);
      box.querySelectorAll('.btn').forEach((b, i) => b.classList.toggle('focus', i === d.focus));
      return;
    }
    // The same dialog drawn again only moves its focus, which fades (playSlides).
    const slides = o.slideState && o.playSlides;
    const before = slides && box.dataset.id === String(d.id) ? o.slideState(box) : new Map();
    box.dataset.id = d.id;
    const one = d.buttons.length === 1;
    const esc = o.esc;
    const btn = (b, i) => {
      const cls = `${d.lead && i < d.lead ? ' lead' : ''}${i === d.focus ? ' focus' : ''}${i === d.hold && d.danger ? ' danger' : ''}${i === d.current ? ' cur' : ''}`;
      const ico = i === d.hold ? `<i class="fill"></i><span class="btn-ico">${o.crossGlyph}</span>` : '';
      const icon = d.icons && d.icons[i] ? d.icons[i] : '';
      return `<div class="btn${cls}" data-act="dlg" data-i="${i}">${ico}${icon}<span>${o.format(b)}</span>${i === d.current ? o.check : ''}</div>`;
    };
    box.innerHTML = `<div class="dlg${d.cols ? ' wide' : ''}${d.narrow ? ' narrow' : ''}"><h2>${esc(d.title)}</h2>
      ${d.lines.map((l) => `<p>${o.format(l)}</p>`).join('')}
      ${d.link ? `<p class="dlg-link"><a href="${esc(d.link[1])}" target="_blank" rel="noopener">${esc(d.link[0])}</a></p>` : ''}
      ${d.notes && d.notes.length ? `<div class="notes">${d.notes.map(o.noteHtml).join('')}</div>` : ''}
      ${d.warning ? `<div class="warn${d.error ? ' error' : ''}">${esc(d.warning)}</div>` : ''}
      ${d.input ? `<label class="field${d.focus < 0 ? ' focus' : ''}${d.input.lower ? ' lower' : ''}"><input type="${d.input.type || 'url'}" value="${esc(d.input.value)}"
        placeholder="${esc(d.input.placeholder || '')}" autocomplete="off" autocapitalize="none" autocorrect="off"
        spellcheck="false" enterkeyhint="search" maxlength="${d.input.max || 200}"></label>` : ''}
      <div class="btns${d.vertical ? ' v' : ''}${d.cols ? ' grid' : ''}${d.list ? ' list' : ''}${one ? ' one' : ''}"${
        d.cols ? ` style="grid-template-columns: repeat(${d.cols}, 1fr)"` : ''}>
        ${d.buttons.slice(0, d.shown).map(btn).join('')}
      </div></div>`;
    if (slides) o.playSlides(box, before)();
    const input = box.querySelector('input');
    if (input) {
      // The text is never changed while typing: the console's keyboard keeps
      // its own copy and types a changed letter again.
      input.oninput = () => { d.input.value = input.value; };
      // The PS5 turns Cross into a click wherever its pointer rests, often on
      // the field: with the pointer unused, a press there must not open the
      // keyboard. Only Cross on the focused field does (d.typing), or a click
      // of the pointer itself.
      input.onmousedown = (e) => { if (!o.pointer()) e.preventDefault(); };
      input.onfocus = () => {
        if (!d.typing && !o.pointer()) { input.blur(); return; }
        if (d.focus >= 0) { d.focus = -1; o.render(); }
      };
      // The keyboard closed: Cross now picks the last button.
      input.onblur = () => {
        const was = d.typing;
        d.typing = false;
        if (was && cur === d && d.focus < 0) { d.focus = d.shown - 1; o.render(); }
      };
    }
    // Each render builds the box again: keep where the notes were scrolled to.
    const notes = box.querySelector('.notes');
    if (notes) {
      notes.scrollTop = d.noteScroll || 0;
      notes.onscroll = () => { d.noteScroll = notes.scrollTop; };
    }
  }

  return {
    get current() { return cur; },
    show, close, dismiss, focus, input, render, hints, typingField,
    crossDown, crossUp, pointerDown,
  };
}
