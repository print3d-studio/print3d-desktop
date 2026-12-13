// printed desktop: what the Printer page adds to the phone's screen.
//   - "Printing Now" (job, percent, time left, layer, done at) above the fans
//   - the filament box card: one tile per slot, with what the printer reports is loaded
//   - the Connect Your Printer screen, shown until a printer has been set up
(function () {
  "use strict";
  var LAB = "font-family:Michroma,Outfit,sans-serif;font-size:11px;letter-spacing:.14em;text-transform:uppercase;color:var(--tx-a3a9ad)";
  var NUM = "font-family:Michroma,Outfit,sans-serif";
  function el(html) { var d = document.createElement("div"); d.innerHTML = html; return d.firstElementChild; }
  function esc(s) { return String(s == null ? "" : s).replace(/[&<>"']/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]; }); }
  function safeColor(c) { return /^#[0-9A-Fa-f]{6}$/.test(c || "") ? c : "#3a3d40"; }

  // ---------- Printing now ----------
  var now = null;
  function buildNow() {
    var fans = document.getElementById("fans");
    if (!fans || now) return;
    now = el('<div id="p3-now" style="display:none;flex-direction:column;gap:8px;padding:14px 0 12px;border-top:1px solid var(--bd-w-080)">' +
      '<div style="display:flex;align-items:baseline;justify-content:space-between"><span id="p3-now-lab" style="' + LAB + ';color:var(--tx-5be38a)">Printing Now</span><span id="p3-now-plate" style="' + LAB + '"></span></div>' +
      '<div style="display:flex;align-items:flex-end;justify-content:space-between;gap:12px"><span id="p3-now-job" style="font-family:Outfit,Inter,sans-serif;font-size:17px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;min-width:0"></span>' +
      '<span style="' + NUM + ';font-size:30px;line-height:1;color:var(--tx-5be38a);flex:none"><span id="p3-now-pct">0</span><span style="font-family:Inter,sans-serif;font-size:16px;font-weight:500">%</span></span></div>' +
      '<div style="height:6px;border-radius:9px;background:var(--tk-w-080);overflow:hidden"><div id="p3-now-bar" style="height:100%;width:0;border-radius:9px;background:var(--bg-5be38a)"></div></div>' +
      '<div style="display:grid;grid-template-columns:repeat(3,1fr);text-align:center;padding-top:6px">' +
      '<div><div style="' + LAB + '">Time Left</div><div id="p3-now-left" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div>' +
      '<div><div style="' + LAB + '">Layer</div><div id="p3-now-layer" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div>' +
      '<div><div style="' + LAB + '">Done At</div><div id="p3-now-done" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div></div></div>');
    fans.parentNode.insertBefore(now, fans);
    var pt = document.getElementById("ptotals");
    if (pt) pt.style.display = "none";   // hours and print counts live in Settings on the desktop
  }
  function mins(m) { m = Math.max(0, Math.round(m)); return m >= 60 ? Math.floor(m / 60) + "h " + (m % 60) + "m" : m + "m"; }
  function set(id, text) { var e = document.getElementById(id); if (e && e.textContent !== text) e.textContent = text; }
  function showNow(s) {
    if (!now) return;
    var active = s && s.connected && s.job && (s.phase === "printing" || s.state === "RUNNING" || s.state === "PAUSE" || s.state === "PREPARE" || s.state === "FINISH"), fin = active && s.state === "FINISH";
    now.style.display = active ? "flex" : "none";
    document.body.classList.toggle("p3-busy", !!active);   // the printer drawing makes room (desktop.css)
    if (!active) return;
    set("p3-now-lab", fin ? "Finished" : s.step_name || (s.state === "PAUSE" ? "Paused" : "Printing Now"));
    document.getElementById("p3-now-lab").style.color = s.state === "PAUSE" ? "var(--tx-f5b759)" : "var(--tx-5be38a)";   // amber when paused, with the reason
    set("p3-now-plate", s.plates > 1 ? "Plate " + s.plate + " of " + s.plates : "");
    set("p3-now-job", s.job);
    var pct = Math.max(0, Math.min(100, Math.round(s.percent || 0)));
    set("p3-now-pct", String(pct));
    document.getElementById("p3-now-bar").style.width = pct + "%";
    // A printer that is still heating or levelling reports 0 minutes left: not known yet, not finished.
    var left = typeof s.remaining_min === "number" && (s.remaining_min > 0 || fin) ? s.remaining_min : null;
    set("p3-now-left", left == null ? "-" : mins(left));
    set("p3-now-layer", s.total_layers ? s.layer + " / " + s.total_layers : "");
    if (fin) { set("p3-now-left", "0m"); set("p3-now-done", s.done_at ? new Date(s.done_at * 1000).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" }) : "-"); if (!s.total_layers) set("p3-now-layer", "-"); }
    else set("p3-now-done", left == null ? "-" : new Date(Date.now() + left * 60000).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" }));
  }

  // ---------- filament box ----------
  var lastBox = "", lib = null, libAt = 0;
  // Grams left on the spool in a slot, as the filament library has it; null when that spool
  // is not in the library. A spool with no amount recorded counts as full, as its card shows.
  function gramsIn(slot) {
    if (!lib || !lib.slots || !lib.items) return null;
    var it = lib.items.filter(function (x) { return x.id === lib.slots[slot]; })[0];
    return it ? Math.round(typeof it.grams === "number" ? it.grams : (it.full || 1000)) : null;
  }
  // The name on the card: what the printer says is connected, or just "Filament".
  var BOXES = { 1: "AMS", 2: "AMS Lite", 3: "AMS 2 Pro", 4: "AMS HT", 5: "CFS" };
  // Load and Unload: the slot picked on the card, and what was last asked of the printer.
  var boxPick = "", boxNote = "", boxNoteUntil = 0, boxWant = "", boxSent = 0, boxHot = false, boxFrom = "", boxSaid = false, boxReply = null, boxAsk = null, boxState = null, boxWired = false;
  // A question the printer is asking mid-load (its print_error), and the one just answered.
  var boxErrDone = 0, boxErrDoneAt = 0;
  function isBusy(s) { return s.state === "RUNNING" || s.state === "PAUSE" || s.state === "PREPARE"; }
  // External spool positions are named "EXT" plus the printer's own number for them: one on a
  // one-nozzle printer; on a two-nozzle printer 254 feeds the left nozzle and 255 the right.
  function isExt(slot) { return /^EXT\d+$/.test(slot || ""); }
  function unitOf(slot) { return parseInt(String(slot).slice(3), 10) || 255; }
  function exts(s) {
    var raw = (s.exts && s.exts.length) ? s.exts : (s.ext ? [{ unit: s.ext.unit || 255, type: s.ext.type, color: s.ext.color, tmin: s.ext.tmin, tmax: s.ext.tmax }] : []);
    var list = raw.slice().sort(function (x, y) { return x.unit - y.unit; }), two = list.length > 1;
    return list.map(function (e) {
      return { slot: "EXT" + e.unit, unit: e.unit, type: e.type || "", color: e.color, tmin: e.tmin, tmax: e.tmax,
        label: two ? (e.unit === 254 ? "EXT L" : "EXT R") : "EXT",
        name: two ? (e.unit === 254 ? "the left external spool" : "the right external spool") : "the external spool" };
    });
  }
  function extBy(s, slot) { return exts(s).filter(function (e) { return e.slot === slot; })[0] || null; }
  // The filament unit's slot whose filament is in a nozzle now, or "".
  function loadedSlot(s) {
    var hit = "";
    (s.ams || []).forEach(function (a) { if (a.active) hit = a.slot; });
    (s.nozzles || []).forEach(function (n) { if (!hit && n.feed && /^[A-D][1-4]$/.test(n.feed.name || "")) hit = n.feed.name; });
    return hit;
  }
  // Whether an external position's filament is in its nozzle: the nozzle names it as its
  // source and (where the printer says) feels filament there.
  function extIn(s, unit) {
    return (s.nozzles || []).some(function (n) { return n.feed && n.feed.name === "Ext" && (n.feed.unit || 255) === unit && n.has_filament !== false; });
  }
  function inPrinter(s, slot) { return isExt(slot) ? extIn(s, unitOf(slot)) : (!!slot && loadedSlot(s) === slot); }
  function sayName(s, slot) { var e = isExt(slot) ? extBy(s, slot) : null, a = e ? null : slotBy(s, slot); return e ? e.name : (a && a.label) || slot; }
  function midTemp(a) { return a && typeof a.tmin === "number" && typeof a.tmax === "number" && a.tmax > 0 ? Math.round((a.tmin + a.tmax) / 2) : -1; }
  function slotBy(s, name) { return (s.ams || []).filter(function (a) { return a.slot === name; })[0] || null; }
  function publish(obj) { if (window.__p3dEnv) window.__p3dEnv.publish(JSON.stringify(obj)); }
  // The printer's own load and unload command, as the maker's software sends it.
  function changeFilament(load, slot) {
    var s = boxState; if (!s || !s.connected || isBusy(s) || boxWant || !window.__p3dEnv) return;
    var msg = { print: { command: "ams_change_filament", sequence_id: "0" } };
    var k2 = window.P3D_CREALITY((window.P3DBridge.info() || {}).model);
    if (k2) {
      // A K2 takes it on Creality's own socket: box 1 is the CFS, materialId its slot 0 to 3. The printer heats, cuts and purges by itself.
      if (isExt(slot) || !/^A[1-4]$/.test(slot)) return;
      msg = { k2: { set: { feedInOrOut: { boxId: 1, materialId: parseInt(slot.slice(1), 10) - 1, isFeed: load ? 1 : 0 } } } };
    } else if (isExt(slot)) {
      // An external spool: its position's own number, slot 0 to load at the middle of its
      // temperature range, target and slot 255 at 210 degrees to unload.
      var unit = unitOf(slot), mid = midTemp(extBy(s, slot));
      msg.print.ams_id = unit;
      if (load) { msg.print.curr_temp = mid; msg.print.tar_temp = mid; msg.print.target = unit; msg.print.slot_id = 0; }
      else { msg.print.curr_temp = 210; msg.print.tar_temp = 210; msg.print.target = 255; msg.print.slot_id = 255; }
    } else {
      var box = slot.charCodeAt(0) - 65, tray = parseInt(slot.slice(1), 10) - 1, n = box * 4 + tray;
      msg.print.ams_id = box;
      if (load) {
        msg.print.curr_temp = midTemp(slotBy(s, loadedSlot(s))); msg.print.tar_temp = midTemp(slotBy(s, slot));
        msg.print.target = n === 0 ? box : n; msg.print.slot_id = tray;
      } else { msg.print.curr_temp = 210; msg.print.tar_temp = 210; msg.print.target = 255; msg.print.slot_id = 255; }
    }
    publish(msg);
    var what = sayName(s, slot);
    boxNote = load ? (isExt(slot) ? "Loading " + what + ". Push the filament in at the printer until it grips." : "Loading " + what + ". This takes about two minutes.") : "Unloading " + what + ".";
    boxReply = null; boxSent = Date.now(); boxNoteUntil = boxSent + 300000; boxWant = load ? slot : "none"; boxFrom = load ? "" : slot; boxHot = false;
    lastBox = ""; showBox(s);
  }
  // What Unload would take out: the picked one when it is in a nozzle, otherwise whichever is.
  function unloadTarget(s) {
    if (boxPick && inPrinter(s, boxPick)) return boxPick;
    var slot = loadedSlot(s); if (slot) return slot;
    var e = exts(s).filter(function (x) { return extIn(s, x.unit); })[0];
    return e ? e.slot : "";
  }
  // The question the printer is asking in the middle of a filament change, if any: its
  // print_error in the filament family (07xx) while it is not printing. Two answers each, sent
  // as the maker's software sends them (ams_control resume, done or abort).
  function printerQuestion(s) {
    var pe = (Number(s.print_error) || 0) >>> 0;
    if (!pe || isBusy(s) || (pe >>> 24) !== 0x07) return null;
    if (pe === boxErrDone && Date.now() - boxErrDoneAt < 12000) return null;
    var side = ((pe >>> 16) & 0xFF) === 0xFE ? "left " : ((pe >>> 16) & 0xFF) === 0xFF ? "right " : "";
    if ((s.nozzles || []).length < 2) side = "";
    if ((pe & 0xFFFF) === 0x8007)
      return { code: pe, text: "Look at the " + side + "nozzle. Has filament come out of it?", no: ["Not Yet, Retry", "resume"], yes: ["Yes, It Has", "done"] };
    return { code: pe, text: "The printer is waiting for the filament. Push it into the " + side + "inlet until it grips, then try again.", no: ["Stop Loading", "abort"], yes: ["Try Again", "resume"] };
  }
  function wireBox(card) {
    if (boxWired) return; boxWired = true;
    card.addEventListener("click", function (e) {
      var t = e.target.closest("[data-slot]"), act = e.target.closest("[data-fil]"), what = act ? act.getAttribute("data-fil") : "";
      if (t) { boxPick = boxPick === t.getAttribute("data-slot") ? "" : t.getAttribute("data-slot"); lastBox = ""; if (boxState) showBox(boxState); return; }
      if (what === "ask-no") { boxAsk = null; lastBox = ""; if (boxState) showBox(boxState); return; }
      if (what === "ask-yes" && boxAsk && boxState && !isBusy(boxState) && window.__p3dEnv) {
        // The yes, as the maker's software sends it: the printer's answer handed back with the
        // warning marked as read.
        var back = JSON.parse(JSON.stringify(boxAsk.reply)), idx = back.err_index;
        back.err_code = 0;
        if (!Array.isArray(back.err_ignored)) back.err_ignored = [];
        back.err_ignored.push(idx);
        back.rm_idx = back.err_ignored.map(function (i) { return { idx: i, mode: 0 }; });
        back.sequence_id = "0";
        publish({ print: back });
        boxFrom = boxAsk.slot; boxAsk = null; boxReply = null;
        boxNote = "Unloading. Wind the filament back onto the spool as it comes out.";
        boxSent = Date.now(); boxNoteUntil = boxSent + 300000; boxWant = "none"; boxHot = false;
        lastBox = ""; showBox(boxState); return;
      }
      if ((what === "q-no" || what === "q-yes") && boxState && window.__p3dEnv) {
        var q = printerQuestion(boxState); if (!q) return;
        var param = (what === "q-yes" ? q.yes : q.no)[1];
        publish({ print: { command: "ams_control", sequence_id: "0", param: param } });
        boxErrDone = q.code; boxErrDoneAt = Date.now();
        if (param === "abort") { boxWant = ""; boxNote = ""; }
        lastBox = ""; showBox(boxState); return;
      }
      if (act && !act.classList.contains("off") && boxState) {
        if (what === "load" && boxPick) changeFilament(true, boxPick);
        else if (what === "unload") { var which = unloadTarget(boxState); if (which) changeFilament(false, which); }
      }
    });
  }
  // A printer with one nozzle (A1 mini): the page is drawn for two, so the right nozzle's
  // readouts go and the left one's are simply "Nozzle".
  function oneNozzle(s) {
    var info = window.P3DBridge ? window.P3DBridge.info() : null;
    var one = (s.nozzles || []).length === 1 || (!(s.nozzles || []).length && info && info.model && !(window.P3D_MODELS[info.model] || {}).two);
    if (document.body.getAttribute("data-one-nozzle") === (one ? "1" : "0")) return;
    document.body.setAttribute("data-one-nozzle", one ? "1" : "0");
    // Marked once, hidden by a style rule: the page's own inline styles are never touched.
    var r = document.getElementById("tc-right-nozzle"), l = document.getElementById("tc-left-nozzle");
    var br = document.getElementById("bv-right"), bl = document.getElementById("bv-left");
    if (r && r.parentNode && r.parentNode.parentNode) r.parentNode.parentNode.setAttribute("data-two-only", "");
    if (br && br.parentNode) br.parentNode.setAttribute("data-two-only", "");
    if (!document.getElementById("p3-one-style")) { var st = document.createElement("style"); st.id = "p3-one-style"; st.textContent = 'body[data-one-nozzle="1"] [data-two-only]{display:none!important}'; document.head.appendChild(st); }
    if (l && l.previousElementSibling) l.previousElementSibling.textContent = one ? "Nozzle" : "Left Nozzle";
    if (bl && bl.previousElementSibling) bl.previousElementSibling.textContent = one ? "Nozzle" : "Left";
  }
  // The printer's name on the page opens the menu of saved printers.
  function buildSwitch() {
    var n = document.getElementById("pname");
    if (!n || document.getElementById("p3-switch")) return;
    var b = el('<span role="button" tabindex="0" id="p3-switch" aria-label="Change printer" style="display:inline-flex;align-items:center;gap:5px;margin-left:10px;height:24px;padding:0 9px;border-radius:999px;background:var(--bg-w-060);border:1px solid var(--bd-w-120);font-family:Inter,sans-serif;font-size:11.5px;letter-spacing:0;text-transform:none;color:var(--tx-d0d4d7);cursor:pointer;vertical-align:middle">Change Printer<svg width="10" height="10" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M6 9l6 6 6-6"/></svg></span>');
    var wrap = document.createElement("span");
    wrap.style.cssText = "display:inline-flex;align-items:center;min-width:0";
    n.parentNode.insertBefore(wrap, n); wrap.appendChild(n); wrap.appendChild(b);
    b.addEventListener("click", function () { window.P3DBridge.printerMenu(b); });
  }
  function showBox(s) {
    if (Date.now() - libAt > 5000) { libAt = Date.now(); fetch("/api/library").then(function (r) { return r.json(); }).then(function (d) { lib = d; }).catch(function () {}); }
    var card = document.getElementById("recent-card");
    if (!card) return;
    boxState = s;
    var slots = (s && s.connected && Array.isArray(s.ams)) ? s.ams : [], outs = s && s.connected ? exts(s) : [];
    if (!slots.length && !outs.length) { if (lastBox !== "none") { card.style.display = "none"; lastBox = "none"; } return; }
    var loaded = loadedSlot(s), busy = isBusy(s), extsIn = outs.filter(function (e) { return extIn(s, e.unit); });
    if (boxPick && !(isExt(boxPick) ? extBy(s, boxPick) : slotBy(s, boxPick))) boxPick = "";
    var question = printerQuestion(s);
    // A load is over when the nozzle the printer heated for it is switched off again (the
    // printer names the slot as soon as it starts, minutes before the filament is through).
    // An unload is over when that filament is no longer in a nozzle. Either way, give up
    // waiting after a while.
    var heating = (s.nozzles || []).some(function (n) { return n.target > 0; });
    if (boxWant) {
      if (heating) boxHot = true;
      var since = Date.now() - boxSent;
      var there = boxWant !== "none" && inPrinter(s, boxWant), gone = !boxFrom || !inPrinter(s, boxFrom);
      var over = boxWant === "none" ? (gone && since > 15000) : ((boxHot && !heating && there) || (!boxHot && since > 45000 && there));
      if (over || Date.now() > boxNoteUntil) { boxNote = ""; boxWant = ""; boxPick = ""; }
      // The printer wants a yes first. One case is known: pushing an external spool's filament
      // back out, which someone has to wind up by hand (its code 0502-C033). The printer's own
      // answer is kept, to send back with the yes.
      else if (boxReply && /fail/i.test(boxReply.result) && Number(boxReply.full.err_code) === 0x0502C033 && boxReply.full.err_index !== undefined) {
        boxAsk = { text: "The printer will push this filament back out of the nozzle. Be at the printer to wind it onto the spool so it does not tangle.", reply: boxReply.full, slot: boxFrom };
        boxNote = ""; boxWant = "";
      }
      // The printer said no: pass on its reason.
      else if (boxReply && /fail/i.test(boxReply.result) && /verify failed/i.test(boxReply.reason || boxReply.raw)) { boxNote = DEVMODE + " Nothing was changed."; boxNoteUntil = Date.now() + 30000; boxWant = ""; boxSaid = true; }
      else if (boxReply && /fail/i.test(boxReply.result)) { boxNote = "The printer refused" + (boxReply.reason || boxReply.errno ? ": " + (boxReply.reason || "code " + boxReply.errno).slice(0, 90) + "." : boxReply.raw && boxReply.raw !== "{}" ? " (" + boxReply.raw + ")." : ".") + " Nothing was changed."; boxNoteUntil = Date.now() + 30000; boxWant = ""; boxSaid = true; }
      // Nothing heated and nothing moved: the printer did not take it. Say so instead of waiting.
      else if (!boxHot && !question && since > 30000) { boxNote = "The printer did not start" + (boxReply ? " (it answered: " + (boxReply.result || "nothing") + (boxReply.reason ? ", " + boxReply.reason.slice(0, 60) : "") + ")" : " and gave no answer") + ". Nothing was changed."; boxNoteUntil = Date.now() + 60000; boxWant = ""; boxSaid = true; }
    } else if (boxSaid && Date.now() > boxNoteUntil) { boxNote = ""; boxSaid = false; }
    if (boxAsk && (busy || !inPrinter(s, boxAsk.slot))) boxAsk = null;
    var key = JSON.stringify([slots, outs, s.ams_env, slots.map(function (a) { return gramsIn(a.slot); }), boxPick, boxNote, boxWant, loaded, extsIn.map(function (e) { return e.unit; }), busy, !!boxAsk, question ? question.code : 0]);
    if (key === lastBox) return;
    lastBox = key;
    wireBox(card);
    var DOT = "width:30px;height:30px;border-radius:50%;", tiles = "";
    slots.forEach(function (a) {
      var on = a.slot === loaded, empty = !a.type, pick = a.slot === boxPick;
      tiles += '<div role="button" tabindex="0" data-slot="' + esc(a.slot) + '" aria-label="Slot ' + esc(a.label || a.slot) + '" style="flex:1;min-width:0;cursor:pointer;display:flex;flex-direction:column;align-items:center;gap:6px;padding:12px 6px;border-radius:16px;background:' + (on ? "var(--bg-5be38a-070)" : pick ? "var(--bg-w-080)" : "var(--bg-k-280)") + ';border:1px solid ' + (on ? "var(--bd-5be38a-700)" : pick ? "var(--bd-w-450)" : "var(--bd-w-100)") + '">' +
        (empty ? '<span style="' + DOT + 'border:2px dashed var(--bd-w-280)"></span>' :
          '<span style="' + DOT + 'background:' + safeColor(a.color) + ';border:1.5px solid var(--bd-w-220)"></span>') +
        '<span style="' + NUM + ';font-size:11px;letter-spacing:.08em;color:' + (on ? "var(--tx-5be38a)" : "var(--tx-f4f5f5)") + '">' + esc(a.label || a.slot) + '</span>' +
        '<span style="font-size:11.5px;color:var(--tx-a3a9ad);line-height:1.3;text-align:center">' + (empty ? "Empty" : esc(a.type)) + (!empty && gramsIn(a.slot) !== null ? "<br>" + gramsIn(a.slot) + " g" : typeof a.remain === "number" ? "<br>" + Math.round(a.remain) + "%" : "") + '</span></div>';
    });
    // One tile per external position; with none reported, a plain placeholder as before.
    (outs.length ? outs : [{ slot: "", label: "EXT", type: "" }]).forEach(function (e) {
      var on = e.slot && extIn(s, e.unit), pick = e.slot && e.slot === boxPick;
      tiles += '<div ' + (e.slot ? 'role="button" tabindex="0" data-slot="' + e.slot + '" aria-label="' + esc(e.name) + '" ' : "") + 'style="flex:1;min-width:0;' + (e.slot ? "cursor:pointer;" : "") + 'display:flex;flex-direction:column;align-items:center;gap:6px;padding:12px 6px;border-radius:16px;background:' + (on ? "var(--bg-5be38a-070)" : pick ? "var(--bg-w-080)" : "var(--bg-k-280)") + ';border:1px ' + (on ? "solid var(--bd-5be38a-700)" : pick ? "solid var(--bd-w-450)" : "dashed var(--bd-w-180)") + '">' +
        (e.type ? '<span style="' + DOT + 'background:' + safeColor(e.color) + ';border:1.5px solid var(--bd-w-220)"></span>' :
          '<span style="' + DOT + 'border:2px dashed var(--bd-w-280)"></span>') +
        '<span style="' + NUM + ';font-size:11px;letter-spacing:.08em;white-space:nowrap;color:' + (on ? "var(--tx-5be38a)" : "var(--tx-f4f5f5)") + '">' + esc(e.label) + '</span><span style="font-size:11.5px;color:var(--tx-a3a9ad);line-height:1.3;text-align:center">' + (e.type ? esc(e.type) : "Empty") + '</span></div>';
    });
    var hum = s.ams_env && typeof s.ams_env.humidity === "number" ? '<span style="' + LAB + ';margin-left:auto">Humidity <span style="color:var(--tx-5be38a)">' + Math.round(s.ams_env.humidity) + '<span style="font-family:Inter,sans-serif">%</span></span></span>' : "";
    var title = (slots.length && s.ams_env && BOXES[s.ams_env.kind]) || "Filament";
    // Load takes the picked one; Unload takes what unloadTarget says. Neither while printing,
    // while one is under way, or while a question is open.
    var free = !busy && !boxWant && !boxAsk && !question, pickExt = isExt(boxPick) ? extBy(s, boxPick) : null, pickSlot = slotBy(s, boxPick);
    var canLoad = free && !!boxPick && !inPrinter(s, boxPick) && (pickExt ? true : !!(pickSlot && pickSlot.type));
    var out = unloadTarget(s), canUnload = free && !!out;
    var tag = function (slot) { var e = isExt(slot) ? extBy(s, slot) : null, a = e ? null : slotBy(s, slot); return e ? e.label : (a && a.label) || slot; };
    var BTN = "flex:1;height:38px;border-radius:999px;display:flex;align-items:center;justify-content:center;font-size:13px;font-weight:500;color:var(--tx-f4f5f5);background:var(--bg-w-070);border:1px solid var(--bd-w-140);cursor:pointer;";
    var GO = BTN + "color:var(--tx-6ef09a);background:var(--bg-5be38a-140);border-color:var(--bd-5be38a-600);font-weight:600;", OFF = "opacity:.4;cursor:default;";
    var inNow = [loaded ? tag(loaded) + " · " + ((slotBy(s, loaded) || {}).type || "") : ""].concat(extsIn.map(function (e) { return e.label + (e.type ? " · " + e.type : ""); })).filter(Boolean);
    var line = boxNote ? boxNote : busy ? "Load and Unload are locked while it prints." : inNow.length ? "In the printer now: " + inNow.join(" and ") : boxPick ? "" : "Pick a slot to load it.";
    var buttons = '<div role="button" tabindex="0" data-fil="load" class="' + (canLoad ? "" : "off") + '" style="' + BTN + (canLoad ? "" : OFF) + '">' + (canLoad ? "Load " + esc(tag(boxPick)) : "Load") + '</div>' +
      '<div role="button" tabindex="0" data-fil="unload" class="' + (canUnload ? "" : "off") + '" style="' + BTN + (canUnload ? "" : OFF) + '">' + (canUnload ? "Unload " + esc(tag(out)) : "Unload") + '</div>';
    var lineHtml = line ? '<div style="font-size:12.5px;color:var(--tx-a3a9ad);line-height:1.4">' + esc(line) + '</div>' : "";
    // A question swaps the two buttons and the line: the printer's own mid-load question
    // first, then the yes it wants before an external unload.
    var AMBER = '<div style="font-size:12.5px;color:var(--tx-f5b759);line-height:1.4;text-wrap:balance">';
    if (question) {
      buttons = '<div role="button" tabindex="0" data-fil="q-no" style="' + BTN + '">' + esc(question.no[0]) + '</div><div role="button" tabindex="0" data-fil="q-yes" style="' + GO + '">' + esc(question.yes[0]) + '</div>';
      lineHtml = AMBER + esc(question.text) + '</div>';
    } else if (boxAsk) {
      buttons = '<div role="button" tabindex="0" data-fil="ask-no" style="' + BTN + '">Cancel</div><div role="button" tabindex="0" data-fil="ask-yes" style="' + GO + '">Unload Now</div>';
      lineHtml = AMBER + esc(boxAsk.text) + '</div>';
    }
    card.innerHTML = '<div style="display:flex;align-items:center;gap:10px"><span style="' + LAB + '">' + esc(title) + '</span>' + hum + '</div>' +
      '<div style="display:flex;gap:8px">' + tiles + '</div>' +
      '<div style="display:flex;gap:8px">' + buttons + '</div>' + lineHtml;
    card.style.display = "flex";
    card.style.flex = "none";
    card.style.gap = "12px";
  }

  // ---------- Live View ----------
  // The printer's camera in place of the drawing. The video is a stream of pictures the app
  // serves on this computer (info.camera); the app says how the camera is doing when asked.
  var live = false, camSrcAt = 0, camLive = false;
  function drawing() { return document.querySelector('section[aria-label="Printer view"]>div[style*="position: relative"]'); }
  // A K2 (and a K1 whose firmware says webrtcSupport) goes the same way: the app receives its video (PrintedK2Video). Played
  // by this page it broke up on a Mac, because the pieces came over UDP and 6 to 8% went missing.
  function isK2Cam() { var i = window.P3DBridge ? window.P3DBridge.info() : null; return !!(i && i.host && window.P3D_CREALITY(i.model) && (window.P3D_MODELS[i.model].rtc || (window.P3DHub && window.P3DHub.k2Rtc()))); }
  // The other Crealitys send a run of pictures this page shows as it is (port 8080). On an Ender-3 V3
  // and a K1 SE the camera is an extra that may not be there.
  function isPicCam() { var i = window.P3DBridge ? window.P3DBridge.info() : null; return !!(i && i.host && window.P3D_CREALITY(i.model) && !isK2Cam()); }
  function picCheck() {
    var img = document.getElementById("p3-cam-img");
    if (img.naturalWidth > 0) {
      showCam("");
      var cb = document.getElementById("p3-cam"), shape = img.naturalWidth + " / " + img.naturalHeight;
      if (cb && cb.style.aspectRatio !== shape) cb.style.aspectRatio = shape;
    } else {
      showCam(Date.now() - picSince > 12000 ? "No Camera Found On This Printer" : "Connecting To Camera");
      if (Date.now() - camSrcAt > 8000) camStart();
    }
  }
  var picSince = 0;
  function camStart() {
    var pic = document.getElementById("p3-cam-img");
    if (isPicCam()) { camSrcAt = Date.now(); pic.src = "http://" + window.P3DBridge.info().host + ":8080/?action=stream&t=" + camSrcAt; return; }
    var info = window.P3DBridge ? window.P3DBridge.info() : null, img = document.getElementById("p3-cam-img");
    if (!info || !info.camera || !img) return;
    camSrcAt = Date.now();
    img.src = info.camera + "&t=" + camSrcAt;
  }
  function setLive(on) {
    live = on;
    var b = document.getElementById("p3-live"), box = document.getElementById("p3-cam"), d = drawing(), img = document.getElementById("p3-cam-img");
    if (!b || !box) return;
    b.classList.toggle("on", on); b.setAttribute("aria-pressed", on ? "true" : "false");
    box.style.display = on ? "block" : "none";
    if (d) d.style.display = on ? "none" : "";
    if (on) { camLive = false; picSince = Date.now(); showCam("Connecting To Camera"); camStart(); if (!isPicCam()) window.P3DBridge.post("printed_camera"); }
    else { if (window.p3dCamFull) window.p3dCamFull(false); else box.classList.remove("full"); img.removeAttribute("src"); }
  }
  function showCam(note) {
    document.getElementById("p3-cam-note").style.display = note ? "flex" : "none";
    document.getElementById("p3-cam-note").textContent = note || "";
    document.getElementById("p3-cam-tag").style.display = note ? "none" : "inline-flex";
    document.getElementById("p3-cam-img").style.visibility = note ? "hidden" : "visible";
  }
  window.P3DCamera = function (m) {
    if (!live || isPicCam()) return;
    var img = document.getElementById("p3-cam-img");
    camLive = !!m.live;
    if (camLive && img.naturalWidth > 0) {
      showCam("");
      // The frame takes the picture's own shape (the A1 mini's is squarer than the X2D's), so
      // there are no dark bars beside it.
      var cb = document.getElementById("p3-cam"), shape = img.naturalWidth + " / " + img.naturalHeight;
      if (cb && cb.style.aspectRatio !== shape) cb.style.aspectRatio = shape;
    }
    else showCam(m.note || "Connecting To Camera");
    // No pictures arriving on this connection: open it again, but not more than every few seconds.
    if ((!camLive || !(img.naturalWidth > 0)) && Date.now() - camSrcAt > 6000) camStart();
  };
  // A printer with Developer Mode off reports everything but turns every command down
  // ("mqtt message verify failed"). Say what to do instead of failing quietly.
  var DEVMODE = "Your printer turned that down. Turn on Developer Mode on the printer: Settings, Network, Developer Mode.";
  var devNoteAt = 0;
  function devModeNote() {
    if (Date.now() - devNoteAt < 20000) return;
    devNoteAt = Date.now();
    var n = document.getElementById("p3-devnote");
    if (!n) { n = el('<div id="p3-devnote" role="alert"></div>'); document.body.appendChild(n); }
    n.textContent = DEVMODE; n.classList.add("on");
    setTimeout(function () { n.classList.remove("on"); }, 12000);
  }
  function buildLive() {
    var state = document.getElementById("pstate"), d = drawing();
    if (!state || !d || document.getElementById("p3-live")) return;
    var b = el('<button type="button" id="p3-live" aria-pressed="false" aria-label="Live View"><svg aria-hidden="true" width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="7" width="12" height="10" rx="2.5"/><path d="M15 10.5l5-2.5v8l-5-2.5"/></svg>Live View</button>');
    state.parentNode.insertBefore(b, state.nextSibling);
    state.parentNode.style.alignItems = "center";
    var box = el('<div id="p3-cam"><img id="p3-cam-img" alt="Live View Of The Printer"><div id="p3-cam-note"></div><span id="p3-cam-tag"><i></i>Live</span>' +
      '<button type="button" id="p3-cam-full" aria-label="Full screen"><svg aria-hidden="true" width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/></svg></button></div>');
    d.parentNode.insertBefore(box, d);
    b.addEventListener("click", function () { setLive(!live); });
    // Full screen: the card it sits in is glass (backdrop-filter), which traps position:fixed inside
    // the card, so the box moves to the page's body while it is full and goes back after.
    var camHome = null, camNext = null;
    function camFull(on) {
      if (on && !box.classList.contains("full")) { camHome = box.parentNode; camNext = box.nextSibling; document.body.appendChild(box); box.classList.add("full"); }
      else if (!on && box.classList.contains("full")) { box.classList.remove("full"); if (camHome) camHome.insertBefore(box, camNext && camNext.parentNode === camHome ? camNext : null); }
    }
    document.getElementById("p3-cam-full").addEventListener("click", function () { camFull(!box.classList.contains("full")); });
    window.p3dCamFull = camFull;
    document.addEventListener("keydown", function (e) { if (e.key === "Escape") camFull(false); });
    // A click on the picture while it is full screen goes back too.
    box.addEventListener("click", function (e) { if (box.classList.contains("full") && !e.target.closest("button")) camFull(false); });
    setInterval(function () { if (!live || !window.P3DBridge) return; if (isPicCam()) picCheck(); else window.P3DBridge.post("printed_camera"); }, 1500);
    // The app asks for Live View when the user chose to watch a print it has just started.
    window.P3DAction = (function (prev) { return function (name) { if (name === "live") { if (!live) setLive(true); } else if (typeof prev === "function") prev(name); }; })(window.P3DAction);
  }

  function poll() {
    fetch("/api/state", { cache: "no-store" }).then(function (r) { return r.json(); }).then(function (s) { showNow(s); showBox(s); oneNozzle(s); }).catch(function () {});
  }

  // ---------- Connect Your Printer ----------
  var CSS = '#p3-connect{position:fixed;inset:0;z-index:200;display:none;align-items:center;justify-content:center;background:var(--bg-050607);' +
    'background-image:radial-gradient(700px 500px at 60% 55%,var(--gl-5be38a-070),transparent 70%),radial-gradient(600px 420px at 100% 100%,var(--gl-ff8a3d-050),transparent 70%),var(--page);font-family:Inter,sans-serif;color:var(--tx-f4f5f5);overflow:auto}' +
    '#p3-connect .box{margin:auto;min-height:0!important;width:600px;text-align:center;display:flex;flex-direction:column;align-items:center;gap:13px!important;padding:14px 0}' +
    '#p3-connect .hero{font-family:Michroma,sans-serif;font-size:21px;letter-spacing:.06em;line-height:1.35}' +
    '#p3-connect .ld{font-size:14px;color:var(--tx-a3a9ad);line-height:1.5;text-wrap:balance;max-width:460px}' +
    '#p3-connect .pick{font-family:Michroma,sans-serif;font-size:9.5px;letter-spacing:.16em;text-transform:uppercase;color:var(--tx-5be38a);margin-bottom:-4px}' +
    '#p3-connect .tiles{display:none;flex-wrap:wrap;justify-content:center;gap:8px;width:100%}' +
    '#p3-connect[data-maker-on=bambu] .tiles[data-for=bambu],#p3-connect[data-maker-on=creality] .tiles[data-for=creality]{display:flex}' +
    '#p3-connect .tiles .tile{position:relative;width:142px;flex-direction:column;gap:4px;padding:14px 8px 9px;font-size:13px}' +
    '#p3-connect .tiles[data-for=bambu]{gap:7px}#p3-connect .tiles[data-for=bambu] .tile{width:94px;padding:10px 4px 7px;gap:2px;font-size:12px}#p3-connect .tiles[data-for=bambu] .tile svg{width:42px;height:42px}#p3-connect .tiles[data-for=bambu] .tile em{top:5px;right:5px;font-size:5.5px;padding:1px 4px 1px 5px}' +
    '#p3-connect .tile em{position:absolute;top:7px;right:7px;font-style:normal;font-family:Michroma,sans-serif;font-size:6.5px;letter-spacing:.12em;text-transform:uppercase;color:var(--tx-f5b759);border:1px solid var(--bd-f5b759-450);border-radius:999px;padding:2px 5px 2px 6px}' +
    '#p3-connect .mk{display:flex;gap:14px;justify-content:center;margin-top:8px}#p3-connect .mk .tile{width:222px;flex-direction:column;padding:20px 16px 18px;gap:12px;font-size:16px}#p3-connect .mk .tile svg{width:128px;height:128px}' +
    '#p3-connect .mk .tile:hover,#p3-connect .tiles .tile:hover{border-color:var(--bd-w-300)}' +
    '#p3-connect .tile,#p3-connect .hs{box-sizing:border-box}#p3-connect .pv-heat{opacity:1!important}' +
    '#p3-connect .more{font-size:13.5px;color:var(--tx-ff9a4d);margin:4px 0 8px}' +
    '#p3-connect .net{font-size:12.5px;color:var(--tx-a3a9ad);line-height:1.45;text-wrap:balance;max-width:470px}#p3-connect.pickonly .net{display:none}' +
    '#p3-rest{width:100%;display:flex;flex-direction:column;align-items:center;gap:11px}#p3-tiles{width:100%}' +
    '#p3-connect .tile{border-radius:16px;padding:10px;background:var(--bg-w-045);border:1px solid var(--bd-w-100);display:flex;align-items:center;justify-content:center;gap:10px;cursor:pointer;font-size:14px;font-weight:600}' +
    '#p3-connect .tile svg{width:54px;height:54px}' +
    '#p3-connect .tile.on{border-color:var(--bd-5be38a-750);background:var(--bg-5be38a-070)}' +
    '#p3-connect .hs{display:flex;gap:12px;align-items:center;padding:10px 14px;border-radius:16px;background:var(--bg-k-280);font-size:13.5px;text-align:left;width:100%}' +
    '#p3-connect .hs b{width:22px;height:22px;border-radius:50%;display:grid;place-items:center;flex-shrink:0;font-family:Michroma,sans-serif;font-size:10px;font-weight:400;color:var(--tx-5be38a);border:1px solid var(--bd-5be38a-550)}' +
    '#p3-connect .row{display:grid;grid-template-columns:1fr 1fr;gap:10px;width:100%}' +
    '#p3-connect label{display:flex;flex-direction:column;gap:6px;text-align:left;font-size:12px;color:var(--tx-a3a9ad)}' +
    '#p3-connect input{height:44px;border-radius:12px;border:1px solid var(--bd-w-140);background:var(--bg-k-280);color:var(--tx-f4f5f5);font-family:Inter,sans-serif;font-size:15px;padding:0 12px;outline:none;-webkit-user-select:text;user-select:text;width:100%;box-sizing:border-box}' +
    '#p3-connect input:focus{border-color:var(--bd-5be38a-600)}' +
    '#p3-connect .warn{width:100%;text-align:center;text-wrap:balance;border-radius:16px;border:1px solid var(--bd-ff9a4d-450);background:var(--bg-ff9a4d-070);padding:10px 14px;font-size:12.5px;color:var(--tx-ffd2b0);line-height:1.45;box-sizing:border-box}' +
    '#p3-connect .err{width:100%;text-align:left;border-radius:14px;border:1px solid var(--bd-ff6b5e-500);background:var(--bg-ff6b5e-080);padding:10px 14px;font-size:13px;color:var(--tx-ffb4ac);line-height:1.45;box-sizing:border-box}' +
    '#p3-connect .go{height:50px;padding:0 30px;border-radius:999px;display:inline-flex;align-items:center;gap:10px;font-size:15.5px;font-weight:600;background:var(--bg-5be38a-140);border:1px solid var(--bd-5be38a-600);color:var(--tx-6ef09a);cursor:pointer;font-family:Inter,sans-serif}' +
    '#p3-done{display:none;width:100%}#p3-connect.alldone #p3-done{display:flex;flex-direction:column;align-items:center;gap:18px}#p3-connect.alldone .box>*:not(.hero):not(#p3-done){display:none!important}' +
    '#p3-done .pic img{width:200px;height:200px}' +
    '#p3-feed{display:none;width:100%}#p3-connect.feeding #p3-feed{display:flex;flex-direction:column;align-items:center;gap:20px}#p3-connect.feeding .box>*:not(.hero):not(#p3-feed){display:none!important}' +
    '#p3-feed .fl{display:flex;flex-wrap:wrap;justify-content:center;gap:12px;width:100%}#p3-feed .tile{width:186px;box-sizing:border-box;flex-direction:column;gap:8px;padding:16px 10px 12px}#p3-feed .four .tile{width:141px}#p3-feed .tile svg{width:auto!important;max-width:100%;height:112px!important}#p3-feed .tile:hover{border-color:var(--bd-w-300)}' +
    '#p3-feed .tile small{display:block;margin-top:3px;font-size:12px;font-weight:400;color:var(--tx-a3a9ad)}' +
    '#p3-connect .go.off{opacity:.4;pointer-events:none}' +
    '#p3-connect .msg{font-size:13px;color:var(--tx-a3a9ad);min-height:18px}' +
    '#p3-connect.pickonly .ld,#p3-connect.pickonly .hs,#p3-connect.pickonly .row,#p3-connect.pickonly .warn{display:none}' +
    '#p3-connect .row.one{grid-template-columns:1fr}' +
    '#p3-connect .dotnote{width:100%;text-align:center;font-size:12px;color:var(--tx-a3a9ad);margin-top:-4px}' +
    '#p3-connect .found{display:flex;flex-direction:column;gap:8px;width:100%}' +
    '#p3-connect .fnd{display:flex;align-items:center;gap:12px;text-align:left;border-radius:16px;padding:8px 14px;background:var(--bg-w-045);border:1px solid var(--bd-w-100);cursor:pointer}' +
    '#p3-connect .fnd svg{width:44px;height:44px;flex-shrink:0}' +
    '#p3-connect .fnd .tx{display:flex;flex-direction:column;gap:2px;min-width:0;flex:1}' +
    '#p3-connect .fnd b{font-weight:600;font-size:14.5px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}' +
    '#p3-connect .fnd .tx span{font-size:12px;color:var(--tx-a3a9ad)}' +
    '#p3-connect .fnd.on{border-color:var(--bd-5be38a-750);background:var(--bg-5be38a-070)}' +
    '#p3-connect .fnd.no{opacity:.5;cursor:default}' +
    '#p3-connect .fnd .nt{font-size:11.5px;color:var(--tx-a3a9ad);white-space:nowrap}' +
    '#p3-connect .fnd .nt.am{color:var(--tx-f5b759)}' +
    '#p3-connect .look{font-size:13px;color:var(--tx-a3a9ad);padding:12px 14px;border-radius:16px;background:var(--bg-k-280);text-wrap:balance}' +
    '#p3-connect .alt{font-size:13px;color:var(--tx-5be38a);cursor:pointer;margin-top:-4px}' +
    '#p3-connect .alt:empty{display:none}' +
    '#p3-acct{display:none;width:100%}#p3-connect.acct #p3-acct{display:flex;flex-direction:column;align-items:center;gap:13px}#p3-connect.acct .box>*:not(.hero):not(#p3-acct){display:none!important}' +
    '#p3-acct .ok{width:100%;display:flex;gap:12px;align-items:flex-start;text-align:left;font-size:13.5px;line-height:1.5;color:var(--tx-d0d4d7);padding:12px 14px;border-radius:16px;background:var(--bg-w-040);border:1px solid var(--bd-w-100);box-sizing:border-box;cursor:pointer}' +
    '#p3-acct .ok .tick{flex:none;width:20px;height:20px;margin-top:1px;border-radius:6px;border:1.5px solid var(--bd-w-350);display:grid;place-items:center;box-sizing:border-box}' +
    '#p3-acct .ok.on{border-color:var(--bd-5be38a-550)}#p3-acct .ok.on .tick{background:var(--bg-5be38a);border-color:var(--bd-5be38a-750)}' +
    '#p3-acct .ok .tick svg{width:13px;height:13px;fill:none;stroke:var(--tx-050607);stroke-width:2.6;stroke-linecap:round;stroke-linejoin:round;opacity:0}#p3-acct .ok.on .tick svg{opacity:1}' +
    '#p3-acct .small{font-size:12.5px;color:var(--tx-a3a9ad);text-wrap:balance}' +
    '#p3-acode{display:flex;gap:10px;justify-content:center}#p3-acode input{width:52px;height:60px;text-align:center;font-family:Michroma,sans-serif;font-size:22px;padding:0}' +
    '#p3-acct .alt{color:var(--tx-f4f5f5)}#p3-acct .alt.mu{color:var(--tx-a3a9ad)}#p3-rld{display:none}#p3-connect.back #p3-rld{display:block}';
  // Which of our models a printer is, from the code it announces itself with: [key, name to show].
  var CODES = {};
  Object.keys(window.P3D_MODELS).forEach(function (k) { (window.P3D_MODELS[k].codes || []).forEach(function (c) { CODES[c] = [window.P3D_MODELS[k].soon ? "" : k, window.P3D_MODELS[k].name]; }); });
  var ov = null, model = "", maker = "", guessed = false, busy = false, everConnected = false, pickOnly = false;
  // Printers heard on the network, the one picked (its serial), and whether the address is being typed.
  var found = [], picked = "", tried = "", manual = false, manualByUser = false, lookedSince = 0, findTimer = null;
  function g(id) { return document.getElementById(id); }
  // The last step: what feeds it. Only what fits this printer is offered, and what the printer reports is picked already.
  var feeding = false, feedBox = "", feedOn = "", feedTouched = false, feedTimer = null;
  // ---- the account, the last step of setup: name and email, then the emailed code ----
  // acctMode: "create" | "signin" (already a member) | "code". The app answers on the "ai" message.
  var acctOn = false, acctDone = false, acctMode = "create", acctEmail = "", acctTips = false, acctWait = false;
  // Signed out with no printer: sign in first, and the account's printers come back (the app brings them; no setup).
  var signinFirst = false;
  function signedIn() { var a = window.P3DBridge && window.P3DBridge.ai ? window.P3DBridge.ai() : null; return !!(a && a.account && a.account.signed_in); }
  function okEmail(e) { return /^\S+@\S+\.\S+$/.test(e); }
  function codeVal() { var c = "", a = ov.querySelectorAll("#p3-acode input"); for (var i = 0; i < a.length; i++) c += a[i].value; return c.replace(/\D/g, ""); }
  function acctErr(t) { var e = g("p3-aerr"); e.textContent = t || ""; e.style.display = t ? "block" : "none"; }
  function account() {
    feeding = true; acctOn = true; clearInterval(feedTimer);
    ov.classList.remove("feeding", "alldone"); ov.classList.add("acct");
    ov.style.display = "flex"; looking(false);
    if (window.P3DBridge) window.P3DBridge.post("printed_ai_status", {});
    acctDraw();
    setTimeout(function () { g(acctMode === "create" ? "p3-an" : "p3-ae").focus(); }, 0);
  }
  function acctDraw() {
    var code = acctMode === "code", create = acctMode === "create";
    var a = window.P3DBridge && window.P3DBridge.ai ? window.P3DBridge.ai() : null, busy = !!(a && a.account && a.account.busy) || acctWait;
    ov.querySelector(".hero").textContent = code ? "CHECK YOUR EMAIL" : create ? "CREATE YOUR ACCOUNT" : "WELCOME BACK";
    g("p3-ald").textContent = code ? "We sent a 6-digit code to " + acctEmail + "." : create ? "It's free, and it keeps your filament and printers backed up." : "Sign in. Your printers and filament are saved to your account.";
    g("p3-arow").style.display = code ? "none" : "";
    g("p3-anl").style.display = create ? "" : "none";
    g("p3-aok").style.display = create ? "" : "none";
    g("p3-acode").style.display = code ? "" : "none";
    var email = g("p3-ae").value.trim();
    var ok = code ? codeVal().length === 6 : okEmail(email) && (!create || (g("p3-an").value.trim().length > 0 && g("p3-al").value.trim().length > 0));
    g("p3-ago").textContent = code ? "Continue" : "Send My Code";
    g("p3-ago").classList.toggle("off", !ok || busy);
    g("p3-asm").textContent = code ? "Not there? Look in your Promotions or Spam folder." : "No password. We email you a 6-digit code.";
    g("p3-aalt").textContent = code ? "Send A New Code" : signinFirst ? "Back" : create ? "Already Have An Account? Sign In" : "New Here? Create An Account";
    g("p3-aalt2").textContent = code ? "Use A Different Email" : "";
  }
  function acctGo() {
    if (g("p3-ago").classList.contains("off")) return;
    acctErr("");
    if (acctMode === "code") {
      acctWait = true; acctDraw();
      window.P3DBridge.post("printed_account_signin", { email: acctEmail, code: codeVal(), name: acctFrom === "create" ? acctName() : "", marketing: acctFrom === "create" && acctTips });
      return;
    }
    acctEmail = g("p3-ae").value.trim(); acctFrom = acctMode; acctWait = true; acctDraw();
    window.P3DBridge.post("printed_account_code", { email: acctEmail });
  }
  var acctFrom = "create";
  // The account keeps one name: first and last, as typed (Ian, 2026-12-12: First Name and Last Name, not Your Name).
  function acctName() { return (g("p3-an").value.trim() + " " + g("p3-al").value.trim()).trim(); }
  // The app's answer: a code was sent, it went wrong, or the account is signed in (setup carries on).
  function acctHeard(m) {
    if (!acctOn || !m) return;
    var ac = (m.ai && m.ai.account) || {}, note = m.account_note || "";
    if (ac.signed_in && signinFirst) { signinFirst = false; acctOn = false; acctDone = true; acctWait = false; feeding = false; ov.classList.remove("acct"); refresh(); return; }
    if (ac.signed_in) { acctOn = false; acctDone = true; acctWait = false; ov.classList.remove("acct"); finish(); return; }
    if (note === "code_sent") { acctWait = false; acctMode = "code"; var b = ov.querySelectorAll("#p3-acode input"); for (var i = 0; i < b.length; i++) b[i].value = ""; acctDraw(); b[0].focus(); return; }
    // A note that is one word ("line", "signed_in") is the app's own: only a sentence is shown.
    if (note && note.indexOf(" ") >= 0) { acctWait = false; acctErr(note); }
    if (!ac.busy) acctWait = false;
    acctDraw();
  }
  var aiBefore = window.P3DAi;
  window.P3DAi = function (m) { if (aiBefore) aiBefore(m); acctHeard(m); };
  function feedPick(b) { feedOn = b; var a = ov.querySelectorAll("#p3-feed .tile"); for (var i = 0; i < a.length; i++) { a[i].classList.toggle("on", a[i].getAttribute("data-box") === b); a[i].setAttribute("aria-pressed", a[i].getAttribute("data-box") === b ? "true" : "false"); } }
  function feed(can) {
    if (feeding) return;
    feeding = true; feedTouched = false;
    var art = window.P3D_BOXART || {}, f = g("p3-feed");
    ov.classList.add("feeding");
    ov.classList.remove("alldone");
    ov.querySelector(".hero").textContent = "WHAT FEEDS YOUR " + (window.P3D_MODELS[model] || {}).name.toUpperCase() + "?";
    f.querySelector(".fl").classList.toggle("four", can.length === 4);
    f.querySelector(".fl").innerHTML = can.map(function (b) { var n = window.P3D_BOXNAMES[b]; return '<div role="button" tabindex="0" class="tile" data-box="' + b + '">' + (art[b] || "") + "<span>" + n[0] + "<small>" + n[1] + "</small></span></div>"; }).join("");
    feedPick(can[0]);
    ov.style.display = "flex"; looking(false);
    clearInterval(feedTimer);
    feedTimer = setInterval(function () {
      var s = window.P3DHub && window.P3DHub.state ? window.P3DHub.state() : null;
      if (feedTouched || !s || !s.connected) return;
      var b = window.P3D_BOXOF(s, model);
      if (b !== "none" && can.indexOf(b) >= 0 && b !== feedOn) feedPick(b);
    }, 500);
  }
  // Straight after connecting: You're All Set, with the printer, before anything else is asked.
  var allSetSeen = false;
  function allSet() {
    feeding = true; allSetSeen = true;
    var m = window.P3D_MODELS[model] || {};
    ov.classList.remove("feeding"); ov.classList.add("alldone");
    ov.querySelector(".hero").textContent = "PRINTER CONNECTED";
    // The same picture setup's last page used to show (guide/printed), dark or light.
    var light = document.documentElement.getAttribute("data-theme") === "light";
    g("p3-donepic").innerHTML = model ? '<img alt="" src="../guide/printed/' + model + (light ? "-light" : "") + '.svg">' : "";
    g("p3-donet").textContent = ""; g("p3-donet").style.display = "none";
    ov.style.display = "flex"; looking(false);
  }
  // After Connect: You're All Set, then What Feeds It (when there is a choice). Then tell the app
  // which printer it is and load the page again so it draws that printer; the pause lets the
  // message reach the app before the page goes away.
  function finish() {
    var can = window.P3D_BOXES(model);
    if (!allSetSeen) { allSet(); return; }
    if (can.length > 1 && !feedBox) { feed(can); return; }
    // Last, an account: a new member makes one here (a returning member signed in during setup).
    if (!acctDone && !signedIn()) { account(); return; }
    feeding = false; clearInterval(feedTimer);
    var b = feedBox || can[0];
    try { localStorage.setItem("p3d-box-" + model, b === "one" ? "none" : b); } catch (e) {}
    fetch("/api/setup/finish", { method: "POST", body: JSON.stringify({ model: model, ams: b !== "one" }) })
      .then(function () { setTimeout(function () { location.reload(); }, 500); });
  }
  function chosen() { for (var i = 0; i < found.length; i++) if (found[i].serial === picked) return found[i]; return null; }
  function known(p) { return CODES[p.model] || null; }

  function buildConnect() {
    var st = document.createElement("style"); st.textContent = CSS; document.head.appendChild(st);
    var pics = window.P3D_PRINTERS || {};
    function list(mk) {
      return '<div class="tiles" data-for="' + mk + '">' + Object.keys(window.P3D_MODELS).filter(function (k) { return window.P3D_MODELS[k].maker === mk && !window.P3D_MODELS[k].soon; })
        .map(function (k) { return '<div role="button" tabindex="0" class="tile" data-model="' + k + '">' + (pics[k] || "") + '<span>' + window.P3D_MODELS[k].name + '</span></div>'; }).join("") + '</div>';
    }
    ov = el('<div id="p3-connect"><div class="box">' +
      '<div class="hero">CONNECT YOUR PRINTER</div><div class="ld" id="p3-rld"></div>' +
      '<div class="mk" id="p3-makers"><div role="button" tabindex="0" class="tile" data-maker="bambu">' + (pics.x2d || "") + '<span>Bambu Lab</span></div>' +
      '<div role="button" tabindex="0" class="tile" data-maker="creality">' + (pics.k2 || "") + '<span>Creality</span></div></div>' +
      '<div class="more" id="p3-more">More Brands Coming Soon</div>' +
      '<div role="button" tabindex="0" class="alt" id="p3-signin" style="display:none;color:var(--tx-f4f5f5);margin-top:6px">Already Have An Account? Sign In</div>' +
      '<div id="p3-rest">' +
      '<div class="pick" id="p3-tl">Which printer is it?</div><div id="p3-tiles">' + list("bambu") + list("creality") + '</div>' +
      '<div class="hs"><b>1</b><span id="p3-s1"></span></div>' +
      '<div class="hs"><b>2</b><span id="p3-s2"></span></div>' +
      '<div class="hs"><b>3</b><span id="p3-s3"></span></div>' +
      '<div class="found" id="p3-found"></div>' +
      '<div class="hs" id="p3-s4"><b>4</b>Enter Your Access Code</div>' +
      '<div class="row" id="p3-row"><label id="p3-hl">Printer Address*<input id="p3-host" autocomplete="off" spellcheck="false" placeholder="192.168.1.50"></label>' +
      '<label id="p3-cl">Access Code<input id="p3-code" type="password" autocomplete="off" spellcheck="false"></label></div>' +
      '<div class="dotnote" id="p3-dotnote">*Please include the dots (.) when typing the address, like 192.168.1.50</div>' +
      '<div role="button" tabindex="0" class="alt" id="p3-alt"></div>' +
      '<div class="warn" id="p3-warn">LAN Only Mode disables Bambu\'s own app and cloud for this printer. PRINT3D works on your home network in its place.</div>' +
      '<div class="net" id="p3-net">The printer and this computer must be on the same network. Guest, office and apartment Wi-Fi often keeps devices apart.</div>' +
      '<div class="err" id="p3-err" style="display:none"></div>' +
      '<button class="go off" id="p3-go">Connect</button><div class="msg" id="p3-msg"></div></div>' +
      '<div id="p3-done"><div class="pic" id="p3-donepic"></div><div class="ld" id="p3-donet"></div><button class="go" id="p3-donego">Continue</button></div>' +
      '<div id="p3-feed"><div class="fl"></div><button class="go" id="p3-feedgo">Continue</button></div>' +
      '<div id="p3-acct"><div class="ld" id="p3-ald"></div>' +
      '<div class="row" id="p3-anl"><label>First Name<input id="p3-an" autocomplete="given-name" spellcheck="false"></label><label>Last Name<input id="p3-al" autocomplete="family-name" spellcheck="false"></label></div>' +
      '<div class="row one" id="p3-arow"><label>Email<input id="p3-ae" type="email" autocomplete="email" spellcheck="false"></label></div>' +
      '<div class="ok" id="p3-aok" role="checkbox" tabindex="0" aria-checked="false"><div class="tick"><svg viewBox="0 0 24 24"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg></div><div>Send me tips and news from PRINT3D. You can stop them any time.</div></div>' +
      '<div id="p3-acode"><input inputmode="numeric" maxlength="1"><input inputmode="numeric" maxlength="1"><input inputmode="numeric" maxlength="1"><input inputmode="numeric" maxlength="1"><input inputmode="numeric" maxlength="1"><input inputmode="numeric" maxlength="1"></div>' +
      '<div class="err" id="p3-aerr" style="display:none"></div>' +
      '<button class="go" id="p3-ago">Send My Code</button><div class="small" id="p3-asm"></div>' +
      '<div role="button" tabindex="0" class="alt" id="p3-aalt"></div><div role="button" tabindex="0" class="alt mu" id="p3-aalt2"></div></div>' +
      '<div role="button" tabindex="0" class="alt" id="p3-other">Choose Another Maker</div><div role="button" tabindex="0" class="alt" id="p3-back"></div></div></div>');
    document.body.appendChild(ov);
    ov.addEventListener("click", function (e) {
      var mk = e.target.closest("[data-maker]");
      if (mk) { if (mk.getAttribute("data-maker") !== maker) { model = ""; picked = ""; tried = ""; manual = manualByUser = false; } maker = mk.getAttribute("data-maker"); guessed = true; lookedSince = Date.now(); if (window.P3DBridge) window.P3DBridge.post("printed_find", { maker: maker }); error(""); refresh(); return; }
      if (e.target.closest("#p3-other")) { if (!busy) { maker = model = picked = ""; manual = manualByUser = false; guessed = true; error(""); refresh(); } return; }
      var bx = e.target.closest("[data-box]");
      if (bx) { feedTouched = true; feedPick(bx.getAttribute("data-box")); return; }
      if (e.target.closest("#p3-feedgo")) { feedBox = feedOn; finish(); return; }
      if (e.target.closest("#p3-donego")) { feeding = false; finish(); return; }
      if (e.target.closest("#p3-aok")) { acctTips = !acctTips; g("p3-aok").classList.toggle("on", acctTips); g("p3-aok").setAttribute("aria-checked", acctTips ? "true" : "false"); return; }
      if (e.target.closest("#p3-ago")) { acctGo(); return; }
      if (e.target.closest("#p3-aalt")) {
        acctErr("");
        if (acctMode === "code") { if (!acctWait) { acctWait = true; acctDraw(); window.P3DBridge.post("printed_account_code", { email: acctEmail }); } }
        else if (signinFirst) { signinFirst = false; acctOn = false; feeding = false; acctMode = "create"; ov.classList.remove("acct"); refresh(); }
        else { acctMode = acctMode === "create" ? "signin" : "create"; acctDraw(); g(acctMode === "create" ? "p3-an" : "p3-ae").focus(); }
        return;
      }
      if (e.target.closest("#p3-signin")) { signinFirst = true; acctMode = "signin"; account(); return; }
      if (e.target.closest("#p3-aalt2")) { acctErr(""); acctMode = acctFrom; acctDraw(); g("p3-ae").focus(); return; }
      var t = e.target.closest(".tile");
      if (t) { model = t.getAttribute("data-model"); refresh(); return; }
      var f = e.target.closest(".fnd");
      if (f && !f.classList.contains("no")) { picked = f.getAttribute("data-serial"); manual = false; manualByUser = false; var k = known(chosen() || {}); if (k) model = k[0]; refresh(); return; }
      if (e.target.closest("#p3-back")) { var ob = ((window.P3DBridge.info() || {}).others || []).slice(-1)[0]; if (ob) window.P3DBridge.post("printed_switch", { id: ob.id }); return; }
      if (e.target.closest("#p3-alt")) { manual = !manual; manualByUser = manual; if (manual) picked = ""; refresh(); if (manual) g("p3-host").focus(); }
    });
    ["p3-host", "p3-code"].forEach(function (id) { g(id).addEventListener("input", refresh); });
    ["p3-an", "p3-al", "p3-ae"].forEach(function (id) { g(id).addEventListener("input", acctDraw); });
    // The code boxes: one digit each, on to the next as it is typed; a pasted code fills them all.
    var boxes = ov.querySelectorAll("#p3-acode input");
    Array.prototype.forEach.call(boxes, function (bx, i) {
      bx.addEventListener("input", function () {
        var d = bx.value.replace(/\D/g, "");
        if (d.length > 1) { for (var k = 0; k < boxes.length; k++) boxes[k].value = d.charAt(k) || ""; boxes[Math.min(d.length, boxes.length) - 1].focus(); }
        else { bx.value = d; if (d && i < boxes.length - 1) boxes[i + 1].focus(); }
        acctDraw();
        if (codeVal().length === 6) acctGo();
      });
      bx.addEventListener("keydown", function (ev) { if (ev.key === "Backspace" && !bx.value && i > 0) { boxes[i - 1].value = ""; boxes[i - 1].focus(); acctDraw(); } });
      bx.addEventListener("paste", function (ev) { var t = ((ev.clipboardData || window.clipboardData).getData("text") || "").replace(/\D/g, "").slice(0, 6); if (!t) return; ev.preventDefault(); for (var k = 0; k < boxes.length; k++) boxes[k].value = t.charAt(k) || ""; boxes[Math.min(t.length, 6) - 1].focus(); acctDraw(); if (t.length === 6) acctGo(); });
    });
    g("p3-go").addEventListener("click", connect);
    refresh();
    ov.addEventListener("keydown", function (e) { if (e.key !== "Enter") return; if (acctOn) { acctGo(); return; } if (feeding) { if (e.target.closest("[data-box]")) e.target.click(); return; } connect(); });
  }
  // The list of printers heard on the network.
  // A printer already saved is listed, but cannot be added twice.
  function saved(p) { return ((window.P3DBridge.info() || {}).others || []).some(function (o) { return o.host === p.host; }); }
  // Straight after first-run setup the app spends ~15 s getting the slicer ready for the printer
  // picked there, and can take no typing meanwhile: the screen says it is looking for the printer
  // until that is done, then shows it, ready for its access code.
  var wasSettingUp = false;
  function settingUp() { return !!((window.P3DBridge && window.P3DBridge.info()) || {}).setting_up; }
  function returning() { return !!((window.P3DBridge && window.P3DBridge.info()) || {}).returning; }
  function ours() { return settingUp() ? [] : found.filter(function (p) { return (p.maker || "bambu") === maker; }); }
  function drawFound() {
    var mine = ours(), usable = mine.filter(function (p) { var k = known(p); return (!k || k[0]) && !saved(p); });
    // One printer that works with printed and nothing chosen yet: that is the one.
    if (!picked && !manual && usable.length === 1) { picked = usable[0].serial; var k1 = known(usable[0]); if (k1) model = k1[0]; }
    // A returning member: the printer the account knows is the one.
    var mineKnown = usable.filter(function (p) { return !!p.kept; });
    if (!picked && !manual && returning() && mineKnown.length) { picked = mineKnown[0].serial; var k2 = known(mineKnown[0]); if (k2) model = k2[0]; }
    var waited = !settingUp() && lookedSince && Date.now() - lookedSince > (isK2() ? 26000 : 8000);
    var html = mine.map(function (p) {
      var k = known(p), have = saved(p), unsupported = (k && !k[0]) || have, m = k ? k[1] : "";
      var title = p.kept || p.name || (m ? (isK2() ? "Creality " : "Bambu Lab ") + m : isK2() ? "Creality Printer" : "Printer");
      var sub = (m && p.name ? m + " · " : "") + p.host;
      var note = have ? '<span class="nt">Already Added</span>' : unsupported ? '<span class="nt">Not Supported Yet</span>' : (!isK2() && !p.lan_only ? '<span class="nt am">LAN Only Mode Is Off</span>' : "");
      var pic = (k && k[0] && (window.P3D_PRINTERS || {})[k[0]]) || "";
      return '<div role="button" tabindex="0" class="fnd' + (p.serial === picked ? " on" : "") + (unsupported ? " no" : "") + '" data-serial="' + esc(p.serial) + '">' + pic +
        '<div class="tx"><b>' + esc(title) + '</b><span>' + esc(sub) + '</span></div>' + note + '</div>';
    }).join("");
    if (!mine.length) html = '<div class="look">' + (waited ? "No printer found yet. Check it is switched on and on this Wi-Fi, or type its address below." : "Looking for printers on your Wi-Fi") + '</div>';
    g("p3-found").innerHTML = html;
    // Nothing heard after a while: offer the address field without being asked.
    if (!mine.length && waited && !manualByUser && !settingUp()) manual = true;
  }
  // A Creality needs no access code and does not announce itself: the app goes and asks (PrintedFinder::ask_creality).
  function isK2() { return maker === "creality"; }
  function refresh() {
    if (feeding) return;
    // Straight after the first-run setup the slicer is already on the printer picked there: start from it.
    var inf = window.P3DBridge.info() || {}, pre = window.P3D_MODELS[inf.prepare_model];
    // Guessed once, from a real printer: on Windows this page is built while the slicer is still on its
    // blank default (prepare_model ""), and the app sends the printer again when setup finishes.
    if (!guessed && !maker && pre && !pre.soon && !(inf.others || []).length) { maker = pre.maker; if (!model) model = inf.prepare_model; guessed = true; }
    if (model && !pickOnly && window.P3D_MODELS[model]) maker = window.P3D_MODELS[model].maker;
    var back = returning() && !pickOnly && !!maker;
    ov.classList.toggle("back", back);
    ov.querySelector(".hero").textContent = pickOnly ? "WHICH PRINTER IS IT?" : back ? "WELCOME BACK" : maker ? "CONNECT YOUR PRINTER" : "WHO MADE YOUR PRINTER?";
    g("p3-rld").textContent = !ours().length ? "Looking for your printers on your Wi-Fi." : isK2() ? "We found your printer. Press Connect to reconnect." : "We found your printer. Type its access code to reconnect.";
    g("p3-makers").style.display = g("p3-more").style.display = maker || pickOnly ? "none" : "";
    g("p3-signin").style.display = pickOnly || busy || signedIn() || feeding ? "none" : "";
    g("p3-rest").style.display = maker || pickOnly ? "" : "none";
    g("p3-other").style.display = maker && !pickOnly && !busy && !settingUp() ? "" : "none";
    ov.setAttribute("data-maker-on", pickOnly ? "bambu" : maker);
    if (!pickOnly && maker) drawFound();
    var c = chosen(), k = c ? known(c) : null;
    var needModel = pickOnly || manual || (c && !k);
    var all = ov.querySelectorAll(".tile[data-model]"); for (var i = 0; i < all.length; i++) all[i].classList.toggle("on", all[i].getAttribute("data-model") === model);
    g("p3-tl").style.display = needModel && !pickOnly ? "" : "none";
    g("p3-tiles").style.display = needModel ? "" : "none";
    g("p3-found").style.display = pickOnly || (isK2() && manual && !ours().length) ? "none" : "";
    g("p3-hl").style.display = g("p3-dotnote").style.display = manual ? "" : "none";
    g("p3-row").classList.toggle("one", !manual || isK2());
    var busyStart = settingUp();
    if (wasSettingUp && !busyStart) lookedSince = Date.now();
    wasSettingUp = busyStart;
    g("p3-row").style.display = (isK2() && !manual) || busyStart ? "none" : "";
    g("p3-alt").style.display = pickOnly || busyStart ? "none" : "";
    g("p3-alt").textContent = manual ? (ours().length ? "Pick It From The List Instead" : "") : "Type The Address Instead";
    g("p3-s1").textContent = isK2() ? "Turn the printer on and join it to your Wi-Fi" : "Go to Settings, then Network, then toggle on LAN Only Mode";
    g("p3-s2").textContent = isK2() ? (manual ? "On the printer's screen, open Settings, then Network, to see its address" : "You'll see your printer pop up below") : "Toggle on Developer Mode";
    g("p3-s3").textContent = isK2() ? "Type that address below" : manual ? "Type the address and access code shown on your printer's screen" : "You'll see your printer pop up below";
    g("p3-s3").parentNode.style.display = isK2() && !manual ? "none" : "";
    // A returning member has done the printer's settings before: no lessons, just the printer and its code.
    if (back && !manual) { g("p3-s1").parentNode.style.display = g("p3-s2").parentNode.style.display = g("p3-s3").parentNode.style.display = "none"; }
    else g("p3-s1").parentNode.style.display = g("p3-s2").parentNode.style.display = "";
    g("p3-s4").style.display = manual || isK2() || busyStart ? "none" : "";
    g("p3-cl").style.display = isK2() ? "none" : "";
    g("p3-warn").style.display = isK2() || back ? "none" : "";
    // Adding another printer: a way back to the one it was just on (put aside last).
    var back = ((window.P3DBridge.info() || {}).others || []).slice(-1)[0];
    g("p3-back").textContent = back && !busy ? "Cancel And Go Back To " + (back.name || "My Printer") : "";
    var host = manual ? g("p3-host").value.trim() : (c ? c.host : ""), code = g("p3-code").value.trim();
    // An address typed in must have its dots (192.168.1.50): without them it is not an address.
    var dots = !manual || /^[^.\s]+(\.[^.\s]+)+$/.test(host);
    var ok = pickOnly ? !!model : (model && host && dots && (isK2() || code.length >= 6) && !busy);
    g("p3-go").classList.toggle("off", !ok);
    if (pickOnly) { g("p3-msg").textContent = ""; return; }
    // Say what is still missing, so a greyed-out button is never a puzzle.
    if (!busy) g("p3-msg").textContent = ok ? "" : (!host ? (manual ? "Type the printer's address." : (ours().length ? "Pick your printer above." : "")) : !dots ? "" : !model ? "Pick which printer it is." : "Type the access code.");
  }
  function error(text) { var e = g("p3-err"); e.textContent = text || ""; e.style.display = text ? "block" : "none"; }
  function connect() {
    if (pickOnly) { if (model) finish(); return; }
    if (busy || !model) return;
    error(""); tried = model;
    var c = chosen(), host = manual ? g("p3-host").value : (c ? c.host : "");
    fetch("/api/setup/connect", { method: "POST", body: JSON.stringify({ host: host, code: isK2() ? "" : g("p3-code").value, model: model }) })
      .then(function (r) { return r.json().then(function (d) { if (!r.ok) { error(d.error); return; } busy = true; refresh(); g("p3-msg").textContent = "Connecting To The Printer"; }); });
  }
  // The app's answer to "printed_find": every printer heard so far.
  window.P3DFound = function (list) {
    found = (list || []).filter(function (p) { return p && p.serial && p.host; });
    if (picked && !chosen()) picked = "";
    if (ov && ov.style.display !== "none" && !busy) refresh();
  };
  // Keep the app listening for as long as the screen is asking for a printer.
  function looking(on) {
    if (on && !findTimer) {
      lookedSince = Date.now();
      var ask = function () { if (window.P3DBridge) window.P3DBridge.post("printed_find", { maker: maker }); if (ov && ov.style.display !== "none" && !busy && !found.length) refresh(); };
      ask(); findTimer = setInterval(ask, 4000);
    } else if (!on && findTimer) { clearInterval(findTimer); findTimer = null; }
  }
  // A printer is set up but not answering: say so plainly, with what to check. Waits a few
  // seconds first, so an ordinary reconnect does not flash a warning.
  var offEl = null, offSince = 0, offTimer = null;
  function showOffline(link) {
    var down = link.configured && link.state !== "connected" && !busy;
    if (!down) { offSince = 0; if (offEl) offEl.style.display = "none"; return; }
    if (!offSince) offSince = Date.now();
    if (Date.now() - offSince < 6000) { clearTimeout(offTimer); offTimer = setTimeout(function () { if (window.P3DBridge) showOffline(window.P3DBridge.link()); }, 6200 - (Date.now() - offSince)); return; }
    if (!offEl) {
      offEl = el('<div id="p3-off" style="position:fixed;left:50%;bottom:18px;transform:translateX(-50%);z-index:150;max-width:560px;display:none;font-family:Inter,sans-serif;box-shadow:0 18px 40px var(--sh-k-600);align-items:center;gap:10px;border-radius:14px;border:1px solid var(--bd-ff6b5e-500);background:var(--bg-280c0a-920);padding:10px 16px;font-size:13px;color:var(--tx-ffb4ac);line-height:1.4;text-wrap:balance"></div>');
      document.body.appendChild(offEl);
    }
    var why = link.state === "failed" && link.error ? link.error : "";
    offEl.textContent = "Your printer is not answering. Check that it is switched on and on this Wi-Fi." + (why && !/not answer/i.test(why) ? " (" + why + ")" : "");
    offEl.style.display = ov && ov.style.display !== "none" ? "none" : "flex";
  }
  function onLink(link, info) {
    if (!ov || feeding) return;
    if (link.state === "connected") {
      // A Connect from this screen that failed at first (the printer was slow to answer) and then got
      // through on the app's own retry is still that printer: finish with it, never ask which it is.
      if (!busy && tried && !(info && info.model)) { if (!model) model = tried; busy = true; }
      // Connected and the page has forgotten what was picked (it was loaded again): the model setup
      // picked is the one, before asking which printer it is.
      // Only in first setup (one printer, no others saved): when adding another, Prepare still shows the printer
      // in use, and a re-added X2D was saved as the K2 that Prepare showed (Ian, 2026-12-12). Never a Creality
      // model for a Bambu Lab connection, or the other way round.
      var prep = info && !info.model && !(info.others || []).length && window.P3D_MODELS[info.prepare_model];
      var sameKind = prep && (prep.maker === "creality") === (maker === "creality" || (!maker && !g("p3-code").value && !tried));
      if (!busy && prep && sameKind && !prep.soon && !everConnected && ov && ov.style.display !== "none") { model = info.prepare_model; busy = true; }
      // Adding another Bambu Lab printer reloads this page mid-connect: finish with the model that printer
      // announced (the app only fills it for a Bambu Lab connection), never ask which printer it is.
      var said = info && !info.model && window.P3D_MODELS[info.announced_model];
      if (!busy && said && !said.soon) { model = info.announced_model; busy = true; }
      if (busy) { busy = false; tried = ""; error(""); finish(); if (feeding) { everConnected = true; g("p3-code").value = ""; return; } }
      everConnected = true;
      g("p3-code").value = "";
    }
    if (link.state === "failed" && busy) { busy = false; error(link.error); g("p3-msg").textContent = ""; refresh(); }
    // Shown until a printer is set up, and again if the saved one has never answered this session
    // with an access code problem, so the code can be typed again.
    var show = !link.configured || busy || (!everConnected && link.state === "failed" && /access code/i.test(link.error || ""));
    // A saved printer that only needs its access code (brought back from the account, or new to this computer):
    // straight to its address and code box, never Who Made Your Printer.
    if (show && !link.configured && !busy && !maker && info && info.host && window.P3D_MODELS[info.model]) {
      g("p3-host").value = info.host; manual = true; manualByUser = true;
      model = info.model; maker = window.P3D_MODELS[model].maker;
      refresh();
    }
    if (show && link.configured && !busy && link.state === "failed") {
      error(link.error);
      // The saved printer: its address is known, so show it typed in.
      if (info && info.host && !picked && !g("p3-host").value) { g("p3-host").value = info.host; manual = true; manualByUser = true; }
      if (info && info.model) { model = info.model; maker = (window.P3D_MODELS[model] || {}).maker || maker; }
      refresh();
    }
    // Connected, but the app does not know which printer it is (an earlier setup was cut short).
    pickOnly = !show && link.configured && link.state === "connected" && !(info && info.model);
    if (pickOnly) error("");
    ov.classList.toggle("pickonly", pickOnly);
    g("p3-go").textContent = pickOnly ? "Continue" : "Connect";
    ov.style.display = (show || pickOnly) ? "flex" : "none";
    looking(show && !pickOnly);
    if (show || pickOnly) refresh();
    showOffline(link);
  }

  function start() {
    buildNow();
    buildLive();
    buildSwitch();
    buildConnect();
    if (window.P3DBridge) window.P3DBridge.watch(onLink);
    // The printer answers a load or unload with its own short reply; keep the last one, so the
    // card can say why when it refuses.
    if (window.P3DBridge) {
      var recv = window.P3DBridge.recv;
      window.P3DBridge.recv = function (m) {
        try {
          if (m && m.type === "report" && typeof m.text === "string" && /verify failed/i.test(m.text)) devModeNote();
          if (m && m.type === "report" && typeof m.text === "string" && m.text.indexOf("ams_change_filament") >= 0) {
            var pr = (JSON.parse(m.text) || {}).print || {};
            if (pr.command === "ams_change_filament" && boxWant && Date.now() - boxSent < 30000) {
              boxReply = { full: pr, result: String(pr.result || ""), reason: String(pr.reason || ""), errno: pr.errno === undefined ? (pr.err_code === undefined ? "" : String(pr.err_code)) : String(pr.errno) , raw: "" };
              // With no reason given, keep the rest of the answer so it can be read off the card.
              try { var rest = {}; Object.keys(pr).forEach(function (k) { if (k !== "command" && k !== "sequence_id" && k !== "result") rest[k] = pr[k]; }); boxReply.raw = JSON.stringify(rest).slice(0, 160); } catch (e2) {}
              lastBox = "";
            }
          }
        } catch (e) {}
        return recv.apply(this, arguments);
      };
    }
    poll();
    setInterval(poll, 1500);
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start); else start();
})();
