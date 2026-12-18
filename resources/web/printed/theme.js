// Dark or light: set before anything is drawn. The app says which one (window.P3D_THEME) ahead of every page;
// when the owner changes it in Settings, the app calls P3DSetTheme in the pages that are open.
(function () {
  function set(t) { document.documentElement.setAttribute("data-theme", t === "light" ? "light" : "dark"); }
  window.P3DSetTheme = function (t) { window.P3D_THEME = t; set(t); try { window.dispatchEvent(new Event("p3dtheme")); } catch (e) {} };
  set(window.P3D_THEME || (/[?&]theme=light/.test(location.search) ? "light" : "dark"));
})();

// Smooth backdrop. The soft glows behind the panels are radial gradients only a few shades deep spread over
// hundreds of pixels; the browser rounds them to whole 8-bit steps and they show as rings (Ian, Dec 18).
// Here the same glows are drawn again at the screen's own resolution with a little random dither added
// before rounding, and that picture replaces the CSS gradients. Only plain "W H at X% Y%" radial glows
// over a solid colour are handled; a page whose background has anything else is left as it is.
(function () {
  function split(s) { var out = [], d = 0, a = 0; for (var i = 0; i < s.length; i++) { var c = s[i]; if (c === "(") d++; else if (c === ")") d--; else if (c === "," && !d) { out.push(s.slice(a, i).trim()); a = i + 1; } } out.push(s.slice(a).trim()); return out; }
  function rgba(s) { var m = /rgba?\(([^)]+)\)/.exec(s); if (!m) return null; var v = m[1].split(/[\s,\/]+/).filter(Boolean).map(Number); return [v[0], v[1], v[2], v.length > 3 ? v[3] : 1]; }
  function parse(bi) {
    if (!bi || bi === "none") return null;
    var layers = [], parts = split(bi);
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i];
      if (/^linear-gradient\(/.test(p)) { var cs = p.match(/rgba?\([^)]+\)/g) || []; if (cs.every(function (c) { var v = rgba(c); return v && v[3] === 0; })) continue; return null; }
      var m = /^radial-gradient\(\s*([\d.]+)px\s+([\d.]+)px\s+at\s+(-?[\d.]+)%\s+(-?[\d.]+)%\s*,\s*(rgba?\([^)]+\))\s*(?:0%\s*)?,\s*(rgba?\([^)]+\))\s+([\d.]+)%\s*\)$/.exec(p);
      if (!m) return null;
      var c0 = rgba(m[5]), c1 = rgba(m[6]); if (!c0 || !c1 || c1[3] !== 0) return null;
      layers.push({ rx: +m[1], ry: +m[2], px: +m[3] / 100, py: +m[4] / 100, c: c0, stop: +m[7] / 100 });
    }
    return layers.length ? layers : null;
  }
  // A glass panel's own sheen: one "linear-gradient(Ndeg, colour [p%], colour [p%] ...)" over nothing.
  function parseLinear(bi) {
    var m = /^linear-gradient\(\s*(-?[\d.]+)deg\s*,(.*)\)$/.exec(bi || ""); if (!m) return null;
    var st = split(m[2]), stops = [];
    for (var i = 0; i < st.length; i++) { var c = rgba(st[i]), q = /\)\s*([\d.]+)%\s*$/.exec(st[i]); if (!c) return null; stops.push({ c: c, p: q ? +q[1] / 100 : (i / (st.length - 1)) }); }
    return stops.length > 1 ? { deg: +m[1], stops: stops } : null;
  }
  function out(el, key, cv) {
    cv.toBlob(function (b) {
      if (!b) return;
      if (busy.get(el)) URL.revokeObjectURL(busy.get(el));
      var u = URL.createObjectURL(b); busy.set(el, u);
      el.style.setProperty("background-image", "url(" + u + ")", "important");
      el.style.setProperty("background-size", "100% 100%", "important");
      el.style.setProperty("background-repeat", "no-repeat", "important");
      el.style.setProperty("background-origin", "border-box", "important");
    });
  }
  function paintLinear(el, g) {
    var r = el.getBoundingClientRect(), dpr = window.devicePixelRatio || 1, W = Math.round(r.width * dpr), H = Math.round(r.height * dpr);
    if (W < 2 || H < 2 || W * H > 8e6) return;
    var cv = document.createElement("canvas"); cv.width = W; cv.height = H;
    var cx = cv.getContext("2d"), img = cx.createImageData(W, H), d = img.data;
    var a = g.deg * Math.PI / 180, sx = Math.sin(a), sy = -Math.cos(a), len = Math.abs(r.width * Math.sin(a)) + Math.abs(r.height * Math.cos(a)), S = g.stops;
    for (var y = 0; y < H; y++) {
      for (var x = 0; x < W; x++) {
        var t = ((x / dpr - r.width / 2) * sx + (y / dpr - r.height / 2) * sy) / len + 0.5, i = 0;
        while (i < S.length - 2 && t > S[i + 1].p) i++;
        var p0 = S[i], p1 = S[i + 1], f = Math.max(0, Math.min(1, (t - p0.p) / ((p1.p - p0.p) || 1)));
        var A0 = p0.c[3], A1 = p1.c[3], A = A0 + (A1 - A0) * f;   // premultiplied, as CSS mixes them
        var o = (y * W + x) * 4, n = Math.random() + Math.random() - 1;
        if (A <= 0) { d[o + 3] = 0; continue; }
        for (var k = 0; k < 3; k++) d[o + k] = (p0.c[k] * A0 + (p1.c[k] * A1 - p0.c[k] * A0) * f) / A + 0.5;
        d[o + 3] = A * 255 + n + 0.5;
      }
    }
    cx.putImageData(img, 0, 0); out(el, 0, cv);
  }
  var busy = new WeakMap(), seen = new WeakMap(), specs = new WeakMap();
  // What the CSS asks for is read once (with our picture taken off) and kept, so a resize repaints without a flash.
  function spec(el, fresh) {
    var sp = specs.get(el);
    if (sp && !fresh) return sp;
    ["background-image", "background-size", "background-repeat", "background-origin"].forEach(function (k) { el.style.removeProperty(k); });
    var cs = getComputedStyle(el), layers = parse(cs.backgroundImage), bc = rgba(cs.backgroundColor);
    if (layers) {
      var base = bc;
      if (!base || base[3] === 0) base = rgba(getComputedStyle(document.documentElement).backgroundColor);
      if (!base || base[3] === 0) base = [5, 6, 7, 1];
      sp = { layers: layers, base: base };
    } else { var lin = parseLinear(cs.backgroundImage); sp = lin && (!bc || bc[3] === 0) ? { lin: lin } : { none: true }; }
    specs.set(el, sp); return sp;
  }
  function paint(el, key, fresh) {
    var sp = spec(el, fresh);
    if (sp.none) return;
    if (sp.lin) { paintLinear(el, sp.lin); return; }
    var layers = sp.layers, base = sp.base;
    var r = el.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
    var W = Math.round(r.width * dpr), H = Math.round(r.height * dpr);
    if (W < 2 || H < 2 || W * H > 16e6) return;
    var cv = document.createElement("canvas"); cv.width = W; cv.height = H;
    var g = cv.getContext("2d"), img = g.createImageData(W, H), d = img.data;
    var L = layers.slice().reverse();   // CSS lists the top layer first
    for (var y = 0; y < H; y++) {
      var yy = y / dpr;
      for (var x = 0; x < W; x++) {
        var xx = x / dpr, R = base[0], G = base[1], B = base[2];
        for (var k = 0; k < L.length; k++) {
          var l = L[k], dx = (xx - l.px * r.width) / l.rx, dy = (yy - l.py * r.height) / l.ry, t = Math.sqrt(dx * dx + dy * dy) / l.stop;
          if (t >= 1) continue;
          var a = l.c[3] * (1 - t);
          R += (l.c[0] - R) * a; G += (l.c[1] - G) * a; B += (l.c[2] - B) * a;
        }
        var n = (Math.random() + Math.random() - 1), o = (y * W + x) * 4;   // triangular dither, plus or minus one step
        d[o] = R + n + 0.5; d[o + 1] = G + n + 0.5; d[o + 2] = B + n + 0.5; d[o + 3] = 255;
      }
    }
    g.putImageData(img, 0, 0); out(el, key, cv);
  }
  function targets() {
    var list = [document.body], f = document.querySelector("body>div:first-of-type");
    if (f && /radial-gradient/.test(getComputedStyle(f).backgroundImage)) list.push(f);
    var gl = document.querySelectorAll(".glass");
    for (var i = 0; i < gl.length; i++) { var w = gl[i].offsetWidth, h = gl[i].offsetHeight; if (w >= 120 && h >= 80) list.push(gl[i]); }
    return list;
  }
  // Repaint only what is new or has changed size (pages add and resize panels as data comes in).
  var timer = 0;
  function run(all) {
    clearTimeout(timer);
    timer = setTimeout(function () {
      var th = document.documentElement.getAttribute("data-theme");
      targets().forEach(function (el, i) {
        var k = el.offsetWidth + "x" + el.offsetHeight + "@" + (window.devicePixelRatio || 1) + th;
        if (all !== true && seen.get(el) === k) return;
        seen.set(el, k); try { paint(el, i, all === true); } catch (e) {}
      });
    }, 150);
  }
  function start() {
    run(true);
    try { new MutationObserver(function () { run(); }).observe(document.body, { childList: true, subtree: true, attributes: true, attributeFilter: ["class", "style"] }); } catch (e) {}
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start); else start();
  window.addEventListener("resize", function () { run(); });
  window.addEventListener("p3dtheme", function () { run(true); });
})();
