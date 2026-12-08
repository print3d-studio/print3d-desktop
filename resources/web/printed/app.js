// Shared by the app's bundled screens: what the phone-only build does differently from the hub's pages.
(function () {
  // A double tap never zooms the page. Controls that are not wired up without a hub are taken away, not left dead.
  var st = document.createElement('style');
  st.textContent = 'html,body,button,a,svg,canvas,img{touch-action:manipulation}' +
    '#pb-light{grid-column:1/-1}' +
    // Wide screens: the temperature rows stay together at the bottom of their card and the toolhead drawing takes the spare room.
    '@media(min-width:880px){section[aria-label="Temperature targets"]{justify-content:flex-start!important}#thead{flex:1 1 auto!important;min-height:0}#thead{flex-wrap:wrap!important;gap:14px 22px!important}#thead>svg{height:min(48%,170px)!important;width:auto!important;flex:none}}' +
    '[data-off],#btn-door,#btn-clear,section[aria-label="Controls"] button[disabled]:not([id]){display:none!important}';
  document.documentElement.appendChild(st);

  // Enclosed models have a drawing with the AMS on top; the open-frame ones are drawn on their own.
  var WITH_AMS = {}, KNOWN = {};
  Object.keys(window.P3D_MODELS).forEach(function (k) { KNOWN[k] = 1; if (window.P3D_MODELS[k].ams && k !== 'x2d') WITH_AMS[k] = 1; });

  // The temperature labels sit beside the nozzle and the bed of the printer that is drawn.
  function labels(svg) {
    var p = ((svg && svg.getAttribute('data-l')) || '').split(',');
    if (p.length < 2) return;
    [['left', 0], ['right', 0], ['bed', 1], ['chamber', 1]].forEach(function (q) {
      var e = document.getElementById('bv-' + q[0]);
      if (e) e.parentNode.style.top = p[q[1]] + '%';
    });
    svg_ = svg; beside();
  }
  // Beside the machine, never on it: each label keeps a little away from the edge at its own height, whatever the size.
  var svg_ = null;
  function beside() {
    var x = ((svg_ && svg_.getAttribute('data-x')) || '').split(',').map(Number), r = svg_ && svg_.getBoundingClientRect();
    if (x.length < 4 || !r || !r.width) return;
    var vb = (svg_.getAttribute('viewBox') || '').split(/[ ,]+/).map(Number), k = Math.min(r.width / vb[2], r.height / vb[3]), w = vb[2] * k, x0 = r.left + (r.width - w) / 2;
    [['left', 0, 0], ['right', 1, 0], ['bed', 2, 1], ['chamber', 3, 1]].forEach(function (q) {
      var e = document.getElementById('bv-' + q[0]), c = e && e.parentNode;
      if (!c || getComputedStyle(c).position !== 'absolute') return;
      var p = c.parentNode.getBoundingClientRect(), s = c.closest('section').getBoundingClientRect(), half = c.offsetWidth / 2, left = q[1] % 2 === 0;
      if (!half) return;
      var at = x0 + w * x[q[1]] / 100 + (left ? -1 : 1) * (half + 10);
      at = Math.max(s.left + half + 8, Math.min(s.right - half - 8, at));
      var v = Math.round(at - p.left) + 'px';
      if (c.style.left !== v) c.style.left = v;
    });
  }
  setInterval(beside, 700); window.addEventListener('resize', beside);

  /** Swaps the printer picture for the model chosen in setup. The page's own drawing (an X2D with an AMS)
   *  stays in the page, hidden, so the page's code that updates it keeps working. */
  var info0 = null, box = '', noBox = 0, drawn = '';
  function kept(b) { var k = 'p3d-box-' + ((info0 || {}).model || ''); try { if (b) localStorage.setItem(k, b); else return localStorage.getItem(k) || ''; } catch (e) {} return ''; }
  function drawing(info) {
    var old = document.querySelector('svg[viewBox="-64 -674 653 798"]:not([data-model])');
    if (info) info0 = info;
    if (!old) return;
    if (!drawn) labels(old);
    var model = info0 && info0.model, b = box || kept(), ams = b ? window.P3D_DRAWBOX(model, b) : !info0 || info0.ams !== false;
    if (!KNOWN[model]) return;
    var file = model === 'x2d' && ams ? 'x2d with its box' : '/printers/' + model + (ams && WITH_AMS[model] ? '-ams' : '') + '.svg';
    if (file === drawn) return;
    drawn = file;
    var show = function (svg) {
      var was = old.parentNode.querySelector('svg[data-model]');
      if (was) was.remove();
      if (svg) old.parentNode.insertBefore(svg, old);
      old.parentNode.toggleAttribute('data-wide', !!svg && (svg.viewBox.baseVal.width > svg.viewBox.baseVal.height || /^(a1|ender)/.test(model || '')));
      labels(svg || old);
      old.style.display = svg ? 'none' : 'block';
      if (svg) old.setAttribute('aria-hidden', 'true'); else old.removeAttribute('aria-hidden');
    };
    if (file.charAt(0) !== '/') { show(null); return; }
    fetch(file).then(function (r) { return r.ok ? r.text() : null; }).then(function (text) {
      if (!text || drawn !== file) return;
      var d = document.createElement('div');
      d.innerHTML = text;
      var svg = d.querySelector('svg');
      if (!svg) return;
      svg.setAttribute('data-model', model);
      svg.setAttribute('style', (old.getAttribute('style') || 'width:100%;height:100%').replace(/;?\s*display:\s*\w+/g, '') + ';display:block');
      svg.setAttribute('aria-label', old.getAttribute('aria-label') || 'The printer');
      show(svg);
    }).catch(function () {});
  }
  // The printer says itself which filament box it has; the drawing follows. "None" counts once it has held for ten seconds.
  setInterval(function () {
    var s = window.P3DHub && window.P3DHub.state ? window.P3DHub.state() : null;
    if (!s || !s.connected || !info0 || !info0.model) return;
    var k = window.P3D_BOXOF(s, info0.model);
    if (k !== 'none') noBox = 0; else if (!noBox) noBox = Date.now();
    if (k === box || (k === 'none' && Date.now() - noBox < 10000)) return;
    box = k; kept(k); drawing();
  }, 1000);

  function controls() {
    var sec = document.querySelector('section[aria-label="Controls"]');
    if (!sec) return;
    var n = 0, bs = sec.querySelectorAll('button');
    for (var i = 0; i < bs.length; i++) if (getComputedStyle(bs[i]).display !== 'none') n++;
    if (n) sec.style.setProperty('grid-template-columns', 'repeat(' + Math.min(n, 5) + ', minmax(0, 1fr))', 'important');
  }

  /** The Move pad on the Printer screen: nudges the head or the bed by the chosen step, or homes the printer. */
  function movePad() {
    var sec = document.querySelector('section[aria-label="Move"]');
    if (!sec) return;
    var step = 10, bs = sec.querySelectorAll('button'), note = document.createElement('p');
    note.style.cssText = 'margin:0;min-height:18px;text-align:center;text-wrap:balance;font-size:12.5px;color:var(--tx-a3a9ad)';
    sec.appendChild(note);
    var MOVES = { 'Move left': ['x', -1], 'Move right': ['x', 1], 'Move back': ['y', 1], 'Move forward': ['y', -1], 'Bed up': ['z', -1], 'Bed down': ['z', 1] };
    function send(body) {
      note.textContent = '';
      fetch('/api/move', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })
        .then(function (r) { return r.json().then(function (d) { if (!r.ok) note.textContent = d.error || 'That Did Not Work'; }); })
        .catch(function () { note.textContent = 'That Did Not Work'; });
    }
    for (var i = 0; i < bs.length; i++) (function (b) {
      b.removeAttribute('data-off');           // so the page does not grey these out
      var label = b.getAttribute('aria-label') || '', mm = parseFloat(b.textContent);
      if (MOVES[label]) b.addEventListener('click', function () { send({ axis: MOVES[label][0], dist: MOVES[label][1] * step }); });
      else if (/motors off/i.test(b.textContent)) { b.style.display = 'none'; b.parentNode.style.gridTemplateColumns = '1fr'; }
      else if (label === 'Home all axes' || /^\s*home all\s*$/i.test(b.textContent)) b.addEventListener('click', function () { send({ home: true }); });
      else if (mm > 0) b.addEventListener('click', function () {
        step = mm;
        var all = b.parentNode.querySelectorAll('button');
        for (var k = 0; k < all.length; k++) {
          var on = all[k] === b;
          all[k].setAttribute('aria-pressed', on ? 'true' : 'false');
          all[k].style.background = on ? 'var(--bg-w-160)' : 'var(--bg-w-050)';
          all[k].style.borderColor = on ? 'var(--bd-w-400)' : 'var(--bd-w-120)';
        }
      });
    })(bs[i]);
    // A Creality that has to home first (after every print and every power-on): its arrows are dimmed, the
    // one line says what to do, and Home All is outlined, so a dead arrow is never a puzzle.
    var told = '';
    setInterval(function () {
      var s = window.P3DHub && window.P3DHub.state ? window.P3DHub.state() : null;
      if (!s) return;
      var idle = ['RUNNING', 'PAUSE', 'PREPARE'].indexOf(s.state) < 0, need = s.connected && idle ? s.unhomed || '' : '';
      for (var i = 0; i < bs.length; i++) {
        var m = MOVES[bs[i].getAttribute('aria-label') || ''];
        if (m) bs[i].style.opacity = need.indexOf(m[0]) >= 0 ? '0.38' : '';
        else if (/^\s*home all\s*$/i.test(bs[i].textContent)) bs[i].style.borderColor = need ? 'var(--bd-w-450)' : 'var(--bd-w-140)';
      }
      if (need && !note.textContent) note.textContent = told = s.unhomed_note;
      else if (!need && told && note.textContent === told) note.textContent = told = '';
    }, 700);
  }

  function apply() {
    movePad();
    controls();
    fetch('/api/settings', { cache: 'no-store' }).then(function (r) { return r.json(); }).then(function (d) {
      var p = document.getElementById('pname');
      if (p && d && d.name) p.textContent = d.name;
    }).catch(function () {});
    fetch('/api/setup/info', { cache: 'no-store' }).then(function (r) { return r.ok ? r.json() : null; }).then(drawing).catch(function () {});
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', apply); else apply();
})();
