// A toast for a web UI on the PS5, reusable as it is: one short message at a
// time at the bottom of the screen, gone after a few seconds. A new message
// replaces the one shown and starts its time again.
//
//   const toast = createToast({ el: () => document.querySelector('#toast'), format: esc });
//   toast('Scan cancelled');
//
// options:
//   el()        the element it is drawn in; CSS shows it while it has class `show`
//   format(s)   the message as markup (escape it; draw glyph names, **bold**)
//   ms          how long it stays (2600)
//   skip()      true while no toast may show (optional)
function createToast(o) {
  o = Object.assign({ ms: 2600, skip: () => false }, o);
  let timer = 0;
  return function toast(msg) {
    if (o.skip()) return;
    const el = o.el();
    el.innerHTML = o.format(msg);
    el.classList.add('show');
    clearTimeout(timer);
    timer = setTimeout(() => el.classList.remove('show'), o.ms);
  };
}
