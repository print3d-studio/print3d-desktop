// Every printer PRINT3D can be set up with (the app keeps the same keys in PrintedModels.hpp).
// ams: there is a drawing with its filament box, on top or beside it. two: two nozzles. lan: has an Ethernet port. size: how far it moves, in mm. codes: how the printer names
// its model when it announces itself on the network. soon: known to the app, not offered yet.
window.P3D_MODELS = {
  a1mini: { name: "A1 mini", maker: "bambu", ams: 1, codes: ["N1"] },
  a1: { name: "A1", maker: "bambu", ams: 1, codes: ["N2S"] },
  p1p: { name: "P1P", maker: "bambu", ams: 1, codes: ["C11"] },
  p1s: { name: "P1S", maker: "bambu", ams: 1, codes: ["C12"] },
  p2s: { name: "P2S", maker: "bambu", ams: 1, codes: ["N7"] },
  x1c: { name: "X1C", maker: "bambu", ams: 1, codes: ["3DPrinter-X1-Carbon", "BL-P001"] },
  x1e: { name: "X1E", maker: "bambu", ams: 1, codes: ["C13"] },
  h2s: { name: "H2S", maker: "bambu", ams: 1, codes: ["O1S"] },
  h2d: { name: "H2D", maker: "bambu", ams: 1, two: 1, codes: ["O1D"] },
  h2c: { name: "H2C", maker: "bambu", ams: 1, two: 1, codes: ["O1C", "O1C2"] },
  x2d: { name: "X2D", maker: "bambu", ams: 1, two: 1, codes: ["N6"] },
  k2: { name: "K2", maker: "creality", ams: 1, rtc: 1, size: [260, 260, 260], codes: ["F021"] },
  k2pro: { name: "K2 Pro", maker: "creality", rtc: 1, soon: 1, lan: 1, size: [300, 300, 300], codes: ["F012"] },
  k2plus: { name: "K2 Plus", maker: "creality", rtc: 1, soon: 1, lan: 1, size: [350, 350, 350], codes: ["F008"] },
  k1: { name: "K1", maker: "creality", soon: 1, size: [220, 220, 250], codes: ["K1", "K1_CFS-C"] },
  k1c: { name: "K1C", maker: "creality", ams: 1, size: [220, 220, 250], codes: ["K1C", "K1C_CFS-C"] },
  k1max: { name: "K1 Max", maker: "creality", ams: 1, size: [300, 300, 300], codes: ["K1 Max", "K1 Max_CFS-C"] },
  k1se: { name: "K1 SE", maker: "creality", ams: 1, size: [220, 220, 250], codes: ["K1 SE", "K1 SE_CFS-C"] },
  "ender-3v3": { name: "Ender-3 V3", maker: "creality", size: [220, 220, 250], codes: ["F001", "Ender-3 V3"] },
  "ender-3v3ke": { name: "Ender-3 V3 KE", maker: "creality", size: [220, 220, 240], codes: ["F005", "Ender-3 V3 KE"] },
  "ender-3v3plus": { name: "Ender-3 V3 Plus", maker: "creality", size: [300, 300, 330], codes: ["F002", "Ender-3 V3 Plus"] }
};
window.P3D_FULL = function (k) { var m = window.P3D_MODELS[k]; return m ? (m.maker === "creality" ? "Creality " : "Bambu Lab ") + m.name : ""; };
window.P3D_CREALITY = function (k) { return (window.P3D_MODELS[k] || {}).maker === "creality"; };
// What can feed a printer, the likeliest first: 'lite' AMS Lite, 'ams' AMS 2 Pro, 'ams1' the first AMS, 'ht' AMS HT, 'cfs', 'one' a single spool.
window.P3D_BOXES = function (k) {
  if (window.P3D_CREALITY(k)) return /^k/.test(k) ? ["cfs", "one"] : ["one"];
  return /^a1/.test(k) ? ["lite", "one", "ams", "ams1", "ht"] : /^(p1|x1)/.test(k) ? ["ams1", "ams", "ht", "one"] : ["ams", "ams1", "ht", "one"];
};
window.P3D_BOXNAMES = { lite: ["AMS Lite", "Four Spools, On A Stand"], ams: ["AMS 2 Pro", "Four Spools, Dries"], ams1: ["AMS", "Four Spools"], ht: ["AMS HT", "One Spool, Dries"], cfs: ["CFS", "Four Spools"], one: ["External Spool", "One Spool, No Box"] };
// Which of them the printer itself says it has, from its state; 'none' when it reports no box.
window.P3D_BOXOF = function (s, k) {
  var kind = (s.ams_env || {}).kind, n = (s.ams || []).length;
  if (!s.ams_env && !n) return "none";
  return s.creality || kind === 5 ? "cfs" : kind === 2 || (!kind && /^a1/.test(k || "")) ? "lite" : kind === 4 && n < 2 ? "ht" : kind === 1 ? "ams1" : "ams";
};
// The four places of the box that is drawn, each with its spool. Nothing in it: type is "". (A Bambu Lab leaves empty slots out of its list.)
window.P3D_BAYS = function (s) {
  var l = (s && s.ams) || [];
  if (!l.length) return [];
  if (!/^[A-D][1-4]$/.test(l[0].slot || "")) return l.slice(0, 4);
  return [1, 2, 3, 4].map(function (n) { return l.filter(function (a) { return a.slot === l[0].slot.charAt(0) + n; })[0] || { type: "" }; });
};
// Whether the drawing of that printer with a box is the right one for this box (an A1's shows an AMS Lite).
window.P3D_DRAWBOX = function (k, b) { return !/^(none|one|ht)$/.test(b) && (b === "lite") === /^a1/.test(k || ""); };
// printed desktop bridge. Loaded first by every page in this folder.
//
// The pages here are the phone app's own screens. On the phone they ask the app for data
// with fetch('/api/...'), and the app answers from hubcore.js. On the desktop hubcore.js runs
// inside the page itself, and this file is the glue: it answers the same /api requests from
// it, and carries messages between it and the app (PrintedHub.cpp), which owns the real
// connection to the printer.
//   page -> app   window.wx.postMessage({command, data}): printed_hello, printed_connect,
//                 printed_finish, printed_forget, printed_publish, printed_save
//                 printed_send_upload, printed_send_cancel, printed_send_close (send.html)
//   app -> page   P3DBridge.recv({type: init | link | report | action | send | found, ...})
(function () {
  "use strict";
  var store = {}, info = { model: "", ams: true, host: "", configured: false };
  var link = { state: "idle", error: "", configured: false };
  var ready = false, waiting = [], listeners = [];
  var prefs = {}, job = null, ai = null, update = null;

  function post(command, data) {
    var m = JSON.stringify({ sequence_id: Math.round(Date.now() / 1000), command: command, data: data || {} });
    if (window.wx && typeof window.wx.postMessage === "function") window.wx.postMessage(m);
  }

  // What hubcore.js asks of its host.
  window.__p3dEnv = {
    load: function (key) { return Object.prototype.hasOwnProperty.call(store, key) ? store[key] : null; },
    save: function (key, text) { store[key] = text; mine(key, text); post("printed_save", { key: key, value: text }); },
    publish: function (text) { post("printed_publish", { json: text }); },
    now: function () { return Date.now() / 1000; }
  };

  function hub() { return window.P3DHub; }
  function tellHub(reset) {
    if (!hub()) return;
    hub().setLink({ connected: link.state === "connected", configured: !!link.configured, error: link.state === "failed" ? link.error : "", reset: !!reset });
  }
  function changed() { for (var i = 0; i < listeners.length; i++) { try { listeners[i](link, info); } catch (e) {} } }

  function start(m) {
    store = (m && m.store) || {};
    if (m && m.info) info = m.info;
    if (m && m.link) link = m.link;
    if (m && m.prefs) prefs = m.prefs;
    if (m && m.job) job = m.job;
    if (m && m.update) update = m.update;
    if (hub()) hub().reload();
    tellHub(false);
    ready = true;
    var w = waiting; waiting = [];
    for (var i = 0; i < w.length; i++) w[i]();
    changed();
  }

  // ---- which spool feeds which filament (the Send To Printer window and the local API) ----
  function rgb(c) { var m = /^#?([0-9a-f]{6})/i.exec(String(c || "")); if (!m) return null; var n = parseInt(m[1], 16); return [n >> 16, (n >> 8) & 255, n & 255]; }
  function far(a, b) { a = rgb(a); b = rgb(b); if (!a || !b) return 1e9; return Math.pow(a[0] - b[0], 2) + Math.pow(a[1] - b[1], 2) + Math.pow(a[2] - b[2], 2); }
  // "PLA Basic" and "PLA" are the same material as far as matching a spool goes.
  function kind(t) { return String(t || "").toUpperCase().split(/[\s-]/)[0]; }
  // The spools a print can be told to use: the first filament box's slots (A1 to A4) and, on a
  // printer with two nozzles, the external spool on each (n 254 left, 255 right: the printer's
  // own numbers). nozzle: the one that spool feeds (1 left, 2 right, as the slicer counts);
  // the filament box feeds the left.
  function boxSlots(s) {
    var two = ((s && s.exts) || []).length > 1;
    var out = ((s && s.ams) || []).filter(function (a) { return /^A[1-4]$/.test(a.slot) && a.type; }).map(function (a) {
      return { n: parseInt(a.slot.slice(1), 10) - 1, slot: a.slot, label: a.label && a.label !== a.slot ? a.label : undefined, type: a.type, color: a.color, remain: a.remain, nozzle: two ? 1 : 0 };
    });
    // Only an external spool that is really in a nozzle: the printer keeps describing a
    // position long after its spool has gone.
    var live = two ? s.exts.filter(function (e) {
      return (e.unit === 254 || e.unit === 255) && e.type && (s.nozzles || []).some(function (n) { return n.feed && n.feed.name === "Ext" && n.feed.unit === e.unit; });
    }) : [];
    // No filament box and one external position (an A1 mini on its own): that spool is the one tile.
    if (!two && !out.length && s && s.ext && s.ext.type)
      out.push({ n: s.ext.unit === 254 ? 254 : 255, slot: "EXT", ext: true, type: s.ext.type, color: s.ext.color, nozzle: 0 });
    live.forEach(function (e) {
      var name = e.unit === 254 ? "EXT L" : "EXT R";
      out.push({ n: e.unit, slot: name, ext: true, type: e.type, color: e.color, nozzle: e.unit === 254 ? 1 : 2 });
    });
    return out;
  }
  // The external positions with no spool in the nozzle (a two-nozzle printer): shown, not usable.
  function emptyExts(s) {
    if (((s && s.exts) || []).length < 2) return [];
    var live = boxSlots(s);
    return [254, 255].filter(function (u) { return !live.some(function (x) { return x.n === u; }); })
      .map(function (u) { return { n: u, slot: u === 254 ? "EXT L" : "EXT R", ext: true, empty: true }; });
  }
  // The slots a filament can print from: the ones on the nozzle it was sliced for.
  function reach(f, slots) {
    return f && f.nozzle ? slots.filter(function (x) { return !x.nozzle || x.nozzle === f.nozzle; }) : slots;
  }
  // Best spool for a filament: same material first, then the closest colour.
  function bestSlot(f, slots) {
    var pick = null, score = 1e12;
    slots.forEach(function (x) {
      var sc = (kind(x.type) === kind(f.type) ? 0 : 1e10) + far(x.color, f.color);
      if (sc < score) { score = sc; pick = x; }
    });
    return pick;
  }
  // What the window would pick with nobody choosing: one line per filament.
  function plan(filaments) {
    var slots = boxSlots(hub() ? hub().state() : null);
    return (filaments || []).map(function (f) {
      var b = slots.length ? bestSlot(f, reach(f, slots)) : null;
      return { filament: f.index, type: f.type, color: f.color, grams: f.grams, nozzle: f.nozzle === 2 ? "right" : f.nozzle === 1 ? "left" : undefined, spool: b ? b.slot : null,
        spool_type: b ? b.type : null, spool_color: b ? b.color : null, same_material: b ? kind(b.type) === kind(f.type) : null };
    });
  }

  // ---- more than one printer: the menu that changes which one is live -----------------
  // Opens under `anchor`: every saved printer (the live one ticked) and "Add Another Printer".
  var MODEL_NAMES = {}; Object.keys(window.P3D_MODELS).forEach(function (k) { MODEL_NAMES[k] = window.P3D_MODELS[k].name; });
  function closeMenu() { var m = document.getElementById("p3d-pmenu"); if (m) m.parentNode.removeChild(m); document.removeEventListener("mousedown", awayMenu, true); }
  function awayMenu(e) { var m = document.getElementById("p3d-pmenu"); if (m && !m.contains(e.target)) closeMenu(); }
  function printerMenu(anchor) {
    if (document.getElementById("p3d-pmenu")) { closeMenu(); return; }
    var others = (info && info.others) || [], r = anchor.getBoundingClientRect(), m = document.createElement("div");
    m.id = "p3d-pmenu"; m.setAttribute("role", "menu");
    m.style.cssText = "position:fixed;z-index:9000;min-width:240px;max-width:320px;padding:6px;border-radius:16px;background:var(--bg-15181a);border:1px solid var(--bd-w-140);box-shadow:0 18px 40px var(--sh-k-650);font-family:Inter,-apple-system,sans-serif;font-size:13.5px;color:var(--tx-f4f5f5);text-transform:none;letter-spacing:0";
    function row(html, attrs) { return '<div role="menuitem" tabindex="0" ' + attrs + ' style="display:flex;align-items:center;gap:10px;padding:10px 12px;border-radius:11px;cursor:pointer;white-space:nowrap">' + html + '</div>'; }
    function safe(t) { return String(t == null ? "" : t).replace(/[&<>"']/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]; }); }
    var tick = '<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="var(--tx-5be38a)" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round" style="flex:none"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>', gap = '<span style="width:14px;flex:none"></span>';
    function label(name, model) { return '<span style="min-width:0;overflow:hidden;text-overflow:ellipsis">' + safe(name || "My Printer") + '</span><span style="margin-left:auto;padding-left:14px;color:var(--tx-a3a9ad);font-size:12px">' + safe(MODEL_NAMES[model] || "") + '</span>'; }
    var html = "";
    if (link && link.configured) html += row(tick + label(info.name, info.model), 'data-live="1"');
    others.forEach(function (o) { html += row(gap + label(o.name, o.model), 'data-id="' + safe(o.id) + '"'); });
    html += '<div style="height:1px;margin:6px 8px;background:var(--bg-w-100)"></div>' + row('<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="var(--tx-5be38a)" stroke-width="2.2" stroke-linecap="round" style="flex:none"><path d="M12 5v14M5 12h14"/></svg><span style="color:var(--tx-6ef09a)">Add Another Printer</span>', 'data-add="1"');
    // Every printer the plan allows is already saved: a plain grey line takes Add's place.
    var lim = (info && info.printer_limit) || 1000, paid = !(ai && ai.plan && ai.plan.gate && !ai.plan.allowed);
    if ((link && link.configured ? 1 : 0) + others.length >= lim)
      html = html.slice(0, html.lastIndexOf('<div role="menuitem"')) + '<div style="padding:10px 12px;color:var(--tx-a3a9ad);font-size:12.5px;white-space:nowrap">' + (paid ? 'Up to ' + lim + ' printers with PRINT3D Pro' : 'Must have PRINT3D Pro to add a second printer.') + '</div>';
    m.innerHTML = html;
    document.body.appendChild(m);
    var w = m.offsetWidth, left = Math.max(8, Math.min(r.left, window.innerWidth - w - 8));
    m.style.left = left + "px"; m.style.top = (r.bottom + 6) + "px";
    m.addEventListener("mouseover", function (e) { var it = e.target.closest("[role=menuitem]"), all = m.querySelectorAll("[role=menuitem]"); for (var i = 0; i < all.length; i++) all[i].style.background = all[i] === it ? "var(--bg-w-070)" : "transparent"; });
    m.addEventListener("click", function (e) {
      var it = e.target.closest("[role=menuitem]"); if (!it) return;
      closeMenu();
      if (it.getAttribute("data-id")) post("printed_switch", { id: it.getAttribute("data-id") });
      else if (it.getAttribute("data-add")) post("printed_add_printer", {});
    });
    setTimeout(function () { document.addEventListener("mousedown", awayMenu, true); }, 0);
  }

  // ---- the other printers: followed without being on screen ----------------------------
  // Only the page the app asks for cards gets these. Each has a hub of its own; nothing is ever sent to the printer from here.
  var others = {}, OWN = { settings: 1, stats: 1, alerts: 1, slots: 1 };
  function other(m) {
    var o = others[m.id];
    if (m.gone) { delete others[m.id]; return; }
    if (m.store && !o && window.P3DHubFor) {
      o = others[m.id] = { id: m.id, model: m.model, store: m.store, hub: null };
      o.hub = window.P3DHubFor({
        load: function (key) { var from = OWN[key] ? o.store : store; return Object.prototype.hasOwnProperty.call(from, key) ? from[key] : null; },
        save: function (key, text) {
          if (OWN[key]) { o.store[key] = text; post("printed_other_save", { id: o.id, key: key, value: text }); return; }
          // The filament library is shared: what this printer used comes off the same spools.
          store[key] = text; mine(key, text); post("printed_save", { key: key, value: text });
          if (hub()) hub().reload();
        },
        publish: function () { return false; },
        now: function () { return Date.now() / 1000; }
      }, m.model);
    }
    if (!o) return;
    if (m.state) o.hub.setLink({ connected: m.state === "connected", configured: true, error: "" });
    if (m.text) o.hub.onMessage(m.text);
  }
  function nameOf(name, model) { return name && name !== "My Printer" && name !== "My printer" ? name : MODEL_NAMES[model] || "My Printer"; }
  // What every printer is doing, for the phone's lock screen card: the one on screen first.
  function cards() {
    var ask = function (h) { try { return JSON.parse(h.handle("GET", "/api/card", "").body); } catch (e) { return { on: false }; } };
    var called = {};
    try { called = JSON.parse(store.settings || "{}"); } catch (e) {}
    var out = [{ id: info.id || "", name: nameOf(called.name, info.model), model: info.model, live: true, card: ask(hub()) }];
    Object.keys(others).forEach(function (id) {
      var o = others[id], s = {};
      try { s = JSON.parse(o.store.settings || "{}"); } catch (e) {}
      if (id !== info.id) out.push({ id: id, name: nameOf(s.name, o.model), model: o.model, live: false, card: ask(o.hub) });
    });
    return out;
  }

  // What the prints running now take and cost, whichever printer is on screen here: a phone at home talks to the printer
  // itself, and the printer does not know.
  function uses() {
    var out = [], add = function (h, model) {
      var s = {};
      try { s = JSON.parse(h.handle("GET", "/api/state", "").body); } catch (e) {}
      if (s.use && s.job && ["RUNNING", "PAUSE", "PREPARE", "SLICING"].indexOf(s.state) >= 0) out.push({ model: model, job: s.job, use: s.use });
    };
    add(hub(), info.model);
    Object.keys(others).forEach(function (id) { if (id !== info.id) add(others[id].hub, others[id].model); });
    return out;
  }

  // What this page saved lately, per key, so its own echoes can be told apart from other pages' saves.
  var saved = {};
  function mine(key, text) { var l = saved[key] || (saved[key] = []); l.push(text); if (l.length > 12) l.shift(); }
  function isMine(key, text) { return (saved[key] || []).indexOf(text) >= 0; }

  window.P3DBridge = {
    recv: function (m) {
      if (!m) return;
      if (m.type === "init") { if (!ready) start(m); else { if (m.info) info = m.info; if (m.link) link = m.link; if (m.prefs) prefs = m.prefs; tellHub(false); changed(); } }
      else if (m.type === "prefs") { prefs = m.prefs || {}; changed(); }
      else if (m.type === "link") { if (m.link) link = m.link; if (m.info) info = m.info; tellHub(m.reset); changed(); }
      else if (m.type === "report") { if (ready && hub()) hub().onMessage(m.text); }
      else if (m.type === "other") { if (ready) other(m); }
      else if (m.type === "action") { if (typeof window.P3DAction === "function") window.P3DAction(m.name); }
      else if (m.type === "store") {
        // Another page saved something (an alert cleared, a spool added): take it too.
        // The app also sends this page's own saves back to it, and they can arrive late: during
        // several quick saves (Add What Is Loaded adds a spool per slot) an echo of an earlier one
        // would roll the library back and the next spool would overwrite the last. Echoes are skipped.
        if (ready && m.key && store[m.key] !== m.value && !isMine(m.key, m.value)) { store[m.key] = m.value; if (hub()) hub().reload(); if (!OWN[m.key]) Object.keys(others).forEach(function (id) { others[id].hub.reload(); }); changed(); }
      }
      else if (m.type === "easy") { if (typeof window.P3DEasy === "function") window.P3DEasy(m); }
      else if (m.type === "camera") { if (typeof window.P3DCamera === "function") window.P3DCamera(m); }
      else if (m.type === "recent") { if (typeof window.P3DRecent === "function") window.P3DRecent(m.list); if (m.others && typeof window.P3DOthers === "function") window.P3DOthers(m.others); }
      else if (m.type === "cards") { if (typeof window.P3DCards === "function") window.P3DCards(m.cards || []); }
      else if (m.type === "others") { if (typeof window.P3DOthers === "function") window.P3DOthers(m.others || []); }
      else if (m.type === "ai") { ai = m.ai || null; if (typeof window.P3DAi === "function") window.P3DAi(m); }
      else if (m.type === "api") {
        // The app's local API asking what a page would ask (PrintedApi.cpp).
        var st = 503, body = '{"error":"PRINT3D is still starting."}';
        if (ready && hub() && m.path === "/desk/plan") { try { st = 200; body = JSON.stringify({ spools: plan(JSON.parse(m.body || "[]")) }); } catch (e) { st = 400; body = '{"error":"bad request"}'; } }
        else if (ready && hub() && m.path === "/desk/cards") { st = 200; body = JSON.stringify({ cards: cards() }); }
        else if (ready && hub() && m.path === "/desk/uses") { st = 200; body = JSON.stringify({ uses: uses() }); }
        else if (ready && hub()) { try { var h = hub().handle(m.method, m.path, m.body || ""); st = h.status; body = h.body; } catch (e) { st = 500; body = '{"error":"PRINT3D could not answer."}'; } }
        post("printed_api_reply", { id: m.id, status: st, body: body });
      }
      else if (m.type === "send") { if (typeof window.P3DSend === "function") window.P3DSend(m); }
      else if (m.type === "update") { update = m.update || null; if (typeof window.P3DUpdate === "function") window.P3DUpdate(update); }
      else if (m.type === "reload") { location.reload(); }
      else if (m.type === "found") { if (typeof window.P3DFound === "function") window.P3DFound(m.printers || []); }
      else if (m.type === "chat") { if (typeof window.P3DChat === "function") window.P3DChat(m); }
    },
    post: post,
    // The menu of saved printers, opened under an element (a second call closes it).
    printerMenu: printerMenu,
    link: function () { return link; },
    info: function () { return info; },
    prefs: function () { return prefs; },
    // The sliced file waiting to be sent (send.html), or null.
    job: function () { return job; },
    // Which AI apps are connected, once asked for with printed_ai_status.
    ai: function () { return ai; },
    // Updates, as PrintedUpdate::state says them; version is there only when a newer printed is out.
    update: function () { return update; },
    spools: { kind: kind, rgb: rgb, slots: boxSlots, best: bestSlot, reach: reach, empties: emptyExts },
    // fn(link, info) is called now (once ready) and every time the connection changes.
    watch: function (fn) { listeners.push(fn); if (ready) fn(link, info); }
  };

  // ---- the setup requests the phone app answers natively (Direct.setup) ----
  function setup(method, path, body) {
    var d = {};
    try { d = body ? JSON.parse(body) : {}; } catch (e) { d = {}; }
    if (method === "POST" && path === "/api/setup/connect") {
      var host = String(d.host || "").trim(), code = String(d.code || "").trim();
      if (!host || host.length > 64 || !/^[A-Za-z0-9.\-:]+$/.test(host)) return [400, { error: "Enter the printer's address, for example 10.0.0.25." }];
      var k2 = (window.P3D_MODELS[d.model] || {}).maker === "creality";
      if (!k2 && (code.length < 6 || code.length > 16)) return [400, { error: "Enter the 8-character access code from the printer's screen." }];
      link = { state: "connecting", error: "", configured: true };
      post("printed_connect", k2 ? { host: host, model: d.model } : { host: host, code: code });
      return [200, { ok: true }];
    }
    if (method === "GET" && path === "/api/setup/status") return [200, { state: link.state, error: link.state === "failed" ? link.error : "" }];
    if (method === "POST" && path === "/api/setup/finish") {
      if (typeof d.model === "string") info.model = d.model;
      if (typeof d.ams === "boolean") info.ams = d.ams;
      post("printed_finish", { model: info.model, ams: info.ams });
      if (d.name && hub()) hub().handle("POST", "/api/settings", JSON.stringify({ name: d.name }));
      return [200, { ok: true }];
    }
    if (method === "POST" && path === "/api/setup/forget") { post("printed_forget"); return [200, { ok: true }]; }
    if (method === "GET" && path === "/api/setup/info") return [200, info];
    return [404, { error: "not found" }];
  }

  function answer(url, opts) {
    var method = String((opts && opts.method) || "GET").toUpperCase(), body = (opts && typeof opts.body === "string") ? opts.body : "";
    var path = url.split("?")[0], status, text;
    if (path.indexOf("/api/setup/") === 0) { var r = setup(method, path, body); status = r[0]; text = JSON.stringify(r[1]); }
    else if (hub()) { var h = hub().handle(method, path, body); status = h.status; text = h.body; }
    else { status = 500; text = '{"error":"PRINT3D could not answer"}'; }
    return new Response(text, { status: status, headers: { "Content-Type": "application/json" } });
  }

  var realFetch = window.fetch ? window.fetch.bind(window) : null;
  window.fetch = function (input, opts) {
    var url = typeof input === "string" ? input : (input && input.url) || "";
    if (url.indexOf("/api/") === 0) {
      return new Promise(function (resolve) {
        var go = function () { resolve(answer(url, opts)); };
        if (ready) go(); else waiting.push(go);
      });
    }
    if (url.indexOf("/printers/") === 0) {
      var name = url.slice(10).replace(/\.svg$/, ""), text = (window.P3D_PRINTERS || {})[name];
      return Promise.resolve(new Response(text || "", { status: text ? 200 : 404, headers: { "Content-Type": "image/svg+xml" } }));
    }
    return realFetch ? realFetch(input, opts) : Promise.reject(new Error("no fetch"));
  };

  post("printed_hello");
  // Opened outside the app (a browser, for checking the layout): start with nothing saved.
  setTimeout(function () { if (!ready && !(window.wx && window.wx.postMessage)) start(null); }, 600);
})();
