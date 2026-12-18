// PRINT3D Settings: Maintenance and Stats (Ian, Dec 18, 2026).
// Maintenance: each printer gets its maker's schedule (Bambu Lab's and Creality's own guides, see
// PRINT3D-maintenance-schedules.md). A task comes due by time, by print hours, by filament used or
// only when needed. Set Up asks once for the hours the printer's own screen shows, then PRINT3D counts on.
// Stats: what PRINT3D has seen every printer do. Free, both of them.
// Saved under the shared store key "maint" (one object for every printer, by printer id). Not yet kept with the account.
(function(){
  "use strict";
  function $(id){ return document.getElementById(id); }
  function esc(s){ return String(s == null ? "" : s).replace(/[&<>"']/g, function(c){ return {"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]; }); }
  var MON = ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"];
  var DAY = 86400;
  function now(){ return Date.now() / 1000; }
  function md(t){ var d = new Date(t * 1000); return MON[d.getMonth()] + " " + d.getDate(); }
  function mdy(t){ var d = new Date(t * 1000); return MON[d.getMonth()] + " " + d.getDate() + ", " + d.getFullYear(); }
  function kg(g){ return g >= 1000 ? (Math.round(g / 100) / 10) + " kg" : Math.round(g) + " g"; }

  // ---- icons (thin line drawings, like the rest of Settings) ----
  var I = {
    axis: '<path d="M3 12h18M6 9v6M18 9v6"/><path d="M12 4c1.6 2 2.4 3.4 2.4 4.4a2.4 2.4 0 0 1-4.8 0C9.6 7.4 10.4 6 12 4z"/>',
    tube: '<path d="M4 18c4 0 4-12 8-12s4 12 8 12"/>', z: '<path d="M12 3v18M8 6h8M8 10h8M8 14h8M8 18h8"/>',
    plate: '<rect x="3" y="8" width="18" height="8" rx="2"/><path d="M7 12h10"/>', nozzle: '<path d="M8 3h8v5l-2 3v4l-2 3-2-3v-4L8 8z"/>',
    hotend: '<path d="M8 3h8v5l-2 3v4l-2 3-2-3v-4L8 8z"/><path d="M5 21h14"/>',
    cut: '<circle cx="6" cy="7" r="2.5"/><circle cx="6" cy="17" r="2.5"/><path d="M8 8.5 20 17M8 15.5 20 7"/>',
    wave: '<path d="M3 12c2-4 4-4 6 0s4 4 6 0 4-4 6 0"/>',
    fan: '<circle cx="12" cy="12" r="2"/><path d="M12 10c0-4 1-6 3-6s2 3-1 6M14 12c4 0 6 1 6 3s-3 2-6-1M12 14c0 4-1 6-3 6s-2-3 1-6M10 12c-4 0-6-1-6-3s3-2 6 1"/>',
    filter: '<rect x="4" y="5" width="16" height="14" rx="2"/><path d="M8 5v14M12 5v14M16 5v14"/>',
    wipe: '<path d="M4 17h16M6 17V9M10 17V7M14 17V9M18 17V7"/>', gear: '<circle cx="12" cy="12" r="3.2"/><path d="M12 3v3M12 18v3M3 12h3M18 12h3M5.6 5.6l2.1 2.1M16.3 16.3l2.1 2.1M5.6 18.4l2.1-2.1M16.3 7.7l2.1-2.1"/>',
    drop: '<path d="M12 4c3 4 5 6.6 5 9.2a5 5 0 0 1-10 0C7 10.6 9 8 12 4z"/>', check: '<path d="M4 12.5l5 5L20 7"/>',
    belt: '<rect x="3" y="8" width="18" height="8" rx="4"/><circle cx="7" cy="12" r="1.6"/><circle cx="17" cy="12" r="1.6"/>',
    cam: '<rect x="3" y="7" width="18" height="12" rx="2.5"/><circle cx="12" cy="13" r="3.2"/><path d="M8 7l1.5-2.5h5L16 7"/>',
    task: '<rect x="5" y="4" width="14" height="17" rx="2.5"/><path d="M9 9h6M9 13h6M9 17h3"/>'
  };

  // ---- the makers' schedules ----
  // kind: time (n days) | hours (n print hours) | grams (n grams of filament) | need (when needed).
  function T(id, icon, name, kind, n, every){ return {id: id, icon: icon, name: name, kind: kind, n: n, every: every}; }
  var PLATE = T("plate", "plate", "Wash The Build Plate", "need", 0, "When prints stop sticking");
  var NOZ = T("nozzle", "nozzle", "Clean The Nozzle", "need", 0, "When you see buildup on it");
  var HOT = T("hotend", "hotend", "Replace The Hotend", "need", 0, "When it wears out");
  var AMST = T("amstube", "tube", "Check The AMS Feed Tubes", "time", 60, "Every 2 months");
  var FIL = T("filter", "filter", "Replace The Air Filter", "time", 90, "Every 3 months");
  var SCHED = {
    x2d: { maker: "Bambu Lab", tasks: [T("axes", "axis", "Clean And Oil The X And Y Axes", "time", 60, "Every 2 months"),
      T("zdeep", "z", "Deep Clean The Z Axis", "time", 120, "Every 4 months"), AMST, PLATE, NOZ, HOT] },
    h2: { maker: "Bambu Lab", tasks: [T("xaxis", "axis", "Clean And Oil The X Axis", "time", 30, "Every month"),
      T("yaxis", "axis", "Clean And Oil The Y Axis", "time", 90, "Every 3 months"), AMST, PLATE, NOZ, HOT] },
    x1: { maker: "Bambu Lab", tasks: [T("rods", "axis", "Check The Carbon Rods", "time", 30, "Every month"),
      T("yzrods", "axis", "Clean And Protect The Y And Z Rods", "time", 90, "Every 3 months"),
      T("zscrew", "z", "Grease The Z Lead Screws", "time", 90, "Every 3 months"), FIL, AMST, PLATE, NOZ] },
    p1: { maker: "Bambu Lab", tasks: [T("rods", "axis", "Check The Carbon Rods", "time", 30, "Every month"),
      T("yzrods", "axis", "Clean And Protect The Y And Z Rods", "time", 90, "Every 3 months"),
      T("zscrew", "z", "Grease The Z Lead Screws", "time", 90, "Every 3 months"), AMST, PLATE, NOZ] },
    a1: { maker: "Bambu Lab", tasks: [T("rails", "axis", "Clean And Oil The Rails", "time", 30, "Every month"),
      T("zscrew", "z", "Grease The Z Lead Screws", "time", 90, "Every 3 months"),
      T("gear", "gear", "Clean The Extruder Gear", "grams", 5000, "Every 5 spools"), PLATE, NOZ] },
    a1mini: { maker: "Bambu Lab", tasks: [T("rails", "axis", "Clean And Oil The Rails", "time", 30, "Every month"),
      T("zscrew", "z", "Grease The Z Lead Screw", "time", 90, "Every 3 months"),
      T("gear", "gear", "Clean The Extruder Gear", "grams", 5000, "Every 5 spools"),
      T("cutter", "cut", "Check The Filament Cutter", "grams", 3000, "Every 3 spools"), PLATE, NOZ] },
    k2: { maker: "Creality", tasks: [T("wiper", "wipe", "Check The Nozzle Wiper", "time", 7, "Every week"),
      T("fans", "fan", "Clean The Fans", "time", 7, "Every week"),
      T("xrail", "axis", "Clean And Oil The X Rail", "time", 30, "Every month"),
      T("shaping", "wave", "Run Input Shaping", "time", 30, "Every month"),
      T("cutter", "cut", "Check The Filament Cutter", "grams", 5000, "Every 5 spools"),
      T("yzshafts", "z", "Oil The Y And Z Shafts", "time", 90, "Every 3 months"),
      T("zscrew", "z", "Grease The Z Lead Screws", "time", 90, "Every 3 months"), FIL,
      T("cam", "cam", "Clean The Camera Lenses", "need", 0, "When the picture looks blurry")] },
    k1: { maker: "Creality", tasks: [T("xrods", "axis", "Check And Clean The X Rods", "hours", 300, "Every 300 print hours"),
      T("yzrods", "axis", "Check And Clean The Y And Z Rods", "hours", 300, "Every 300 print hours"),
      T("zscrew", "z", "Grease The Z Lead Screws", "hours", 300, "Every 300 print hours"),
      T("yrust", "drop", "Protect The Y Axis From Rust", "time", 180, "Every 6 months"),
      T("fans", "fan", "Clean The Fans", "time", 7, "Every week"), FIL, NOZ] },
    ender: { maker: "Creality", tasks: [T("selfcheck", "check", "Run The Self Check", "hours", 300, "Every 300 print hours"),
      T("lube", "drop", "Oil The Lead Screws, Rods And Rails", "hours", 500, "Every 500 print hours"),
      T("nozzlenew", "nozzle", "Replace The Nozzle", "hours", 500, "Every 500 print hours"),
      T("belts", "belt", "Check The Belts", "need", 0, "When prints show lines or shifts"),
      T("fans", "fan", "Clean The Fans", "need", 0, "When they get dusty or loud"), PLATE] }
  };
  var CFS = [T("desiccant", "drop", "Check The CFS Desiccant", "time", 14, "Every two weeks"),
             T("cfstube", "tube", "Replace The CFS Feed Tubes", "time", 60, "Every 2 months")];
  var FAM = { x2d: "x2d", h2d: "h2", h2s: "h2", h2c: "h2", x1c: "x1", x1e: "x1", p1p: "p1", p1s: "p1", p2s: "p1",
    a1: "a1", a1mini: "a1mini", k2: "k2", k1c: "k1", k1max: "k1", k1se: "k1", "ender-3v3": "ender", "ender-3v3ke": "ender", "ender-3v3plus": "ender" };
  var NOFILTER = { p1p: 1, p2s: 1, k1se: 1 };
  // Where the printer's own screen shows its print hours.
  var HOURS_AT = {
    x2d: [["On the printer's screen, tap ", "Settings", "."], ["Tap ", "Device And Serial Number", "."], ["Find ", "Printing Time", " and type the hours below."]],
    h2: [["On the printer's screen, tap ", "Settings", "."], ["Tap ", "Device And Serial Number", "."], ["Find ", "Printing Time", " and type the hours below."]],
    x1: [["On the printer's screen, tap ", "Settings", "."], ["Tap ", "Device And Serial Number", "."], ["Find ", "Printing Time", " and type the hours below."]],
    p1: [["On the printer's screen, open ", "Settings", "."], ["Choose ", "Device", "."], ["Find ", "Printing Time", " and type the hours below."]],
    a1: [["On the printer's screen, tap ", "Settings", "."], ["Tap ", "Device", ", then the down arrow."], ["Find ", "Printing Time", " and type the hours below."]],
    a1mini: [["On the printer's screen, tap ", "Settings", "."], ["Tap ", "Device", "."], ["Find ", "Printing Time", " and type the hours below."]],
    k2: [["On the printer's screen, tap ", "Settings", "."], ["Open ", "About", "."], ["Find ", "Total Time", " and type the hours below."]]
  };
  function tasksFor(model, ams){
    var fam = FAM[model], s = SCHED[fam];
    if (!s) return { maker: "", tasks: [PLATE, NOZ] };
    var list = s.tasks.filter(function(t){ return !(t === FIL && NOFILTER[model]) && !(t === AMST && !ams); });
    if (fam === "k2" && ams) list = list.concat(CFS);
    return { maker: s.maker, fam: fam, tasks: list };
  }

  // ---- what is saved ----
  function load(){ var m = {}; try { m = JSON.parse((window.__p3dEnv && window.__p3dEnv.load("maint")) || "{}") || {}; } catch (e) {} if (!m.printers) m.printers = {}; return m; }
  function store(m){ if (window.__p3dEnv) window.__p3dEnv.save("maint", JSON.stringify(m)); }

  // ---- the printers, with their hours and what PRINT3D saw them print ----
  var othersHist = [];
  var prevOthers = window.P3DOthers;
  window.P3DOthers = function(list){ othersHist = Array.isArray(list) ? list : []; if (prevOthers) try { prevOthers(list); } catch (e) {} draw(); };
  function printers(){
    var info = (window.P3DBridge && P3DBridge.info()) || {}, link = (window.P3DBridge && P3DBridge.link()) || {}, s = (window.P3DHub && P3DHub.state()) || {}, st = s.stats || {};
    var out = [];
    if (link.configured) out.push({ id: info.id || "live", live: true, name: s.printer_name || "My Printer", model: info.model || "", ams: !!info.ams,
      connected: !!s.connected, hours: Number(st.hours) || 0, prints: Number(st.prints) || 0, failed: Number(st.failed) || 0, since: st.since || 0, lifetime: !!st.lifetime, grams: Number(st.grams) || 0, log: st.log || [] });
    (info.others || []).forEach(function(o){
      var mine = othersHist.filter(function(h){ return h.printer === (o.name || "My Printer"); });
      out.push({ id: o.id, live: false, name: o.name || "My Printer", model: o.model || "", ams: true, connected: false, hours: Number(o.hours) || 0,
        prints: Number(o.prints) || 0, failed: mine.filter(function(h){ return h.result !== "done"; }).length, since: o.since || 0, lifetime: !!o.lifetime, grams: Number(o.grams) || 0, log: mine });
    });
    return out;
  }
  function gramsSince(p, t){ return (p.log || []).reduce(function(a, h){ return a + ((h.end || 0) > t ? (Number(h.grams) || 0) : 0); }, 0); }

  // ---- Maintenance ----
  var pick = "", menuOpen = false, editing = null, adding = false, lastKey = "";
  function current(){ var ps = printers(); return ps.filter(function(p){ return p.id === pick; })[0] || ps[0] || null; }
  function rec(m, p){ var r = m.printers[p.id]; if (!r) r = m.printers[p.id] = { tasks: {}, extra: [] }; if (!r.tasks) r.tasks = {}; if (!r.extra) r.extra = []; return r; }
  function every(t, own){
    var o = own && own.every;
    return o ? { kind: o.kind, n: o.n, every: o.kind === "time" ? (o.n % 30 === 0 ? (o.n === 30 ? "Every month" : "Every " + o.n / 30 + " months") : o.n % 7 === 0 ? (o.n === 7 ? "Every week" : "Every " + o.n / 7 + " weeks") : "Every " + o.n + " days")
      : o.kind === "hours" ? "Every " + o.n + " print hours" : o.kind === "grams" ? "Every " + (o.n / 1000) + " kg of filament" : "When needed" } : { kind: t.kind, n: t.n, every: t.every };
  }
  // How far along a task is (1 = due), and the words for it.
  function status(t, own, p){
    var e = every(t, own), last = (own && own.last) || 0;
    if (e.kind === "need") return { p: 0, pill: "When Needed", cls: "nd", sub: e.every + (last ? " \u00b7 Last done " + md(last) : "") };
    var p0 = 0, left = "";
    if (e.kind === "time") { var gone = (now() - last) / DAY; p0 = gone / e.n; var d = Math.ceil(e.n - gone); left = d >= 14 ? "In " + Math.round(d / 7) + " Weeks" : d === 1 ? "Tomorrow" : "In " + d + " Days"; }
    else if (e.kind === "hours") { var h = p.hours - ((own && own.hAt) || 0); p0 = h / e.n; left = "In " + Math.max(1, Math.round(e.n - h)) + " Hours"; }
    else { var g = gramsSince(p, last); p0 = g / e.n; left = "In " + kg(Math.max(1, e.n - g)); }
    var sub = e.every + " \u00b7 " + (e.kind === "grams" ? kg(gramsSince(p, last)) + " since last done" : e.kind === "hours" ? Math.round(p.hours - ((own && own.hAt) || 0)) + " hours since last done" : "Last done " + md(last));
    if (p0 >= 1) return { p: 1, pill: "Due Now", cls: "am", sub: sub, bar: 100 };
    if (p0 >= 0.75) return { p: p0, pill: left, cls: "so", sub: sub, bar: Math.round(p0 * 100) };
    return { p: p0, pill: "All Good", cls: "ok", sub: sub, bar: Math.max(3, Math.round(p0 * 100)) };
  }
  var PEN = '<div role="button" tabindex="0" class="pen" data-care="edit" data-t="%ID%" aria-label="Edit"><svg class="ic" viewBox="0 0 24 24" width="14" height="14"><path d="M4 20h4L19 9l-4-4L4 16z"/></svg></div>';
  function drawMaint(){
    var p = current(), pg = $("pg-maint"); if (!pg) return;
    $("mt-none").classList.toggle("hide", !!p); $("mt-has").classList.toggle("hide", !p);
    if (!p) return;
    pick = p.id;
    var m = load(), r = m.printers[p.id], sch = tasksFor(p.model, p.ams), pics = window.P3D_PRINTERS || {};
    var ps = printers();
    $("mt-pick").innerHTML = '<div class="pic">' + (pics[p.model] || "") + '</div><span>' + esc(p.name) + '</span>' + (ps.length > 1 ? '<span class="cv"><svg class="ic" viewBox="0 0 24 24" width="15" height="15"><path d="M6 9l6 6 6-6"/></svg></span>' : "");
    $("mt-pick").classList.toggle("one", ps.length < 2);
    $("mt-menu").classList.toggle("hide", !menuOpen || ps.length < 2);
    $("mt-menu").innerHTML = ps.map(function(o){ return '<div role="button" tabindex="0" class="mi' + (o.id === p.id ? " on" : "") + '" data-care="pick" data-id="' + esc(o.id) + '"><div class="pic">' + (pics[o.model] || "") + '</div><span>' + esc(o.name) + '</span></div>'; }).join("");
    $("mt-pic").innerHTML = pics[(p.model || "") + (p.ams && pics[p.model + "-ams"] ? "-ams" : "")] || pics[p.model] || "";
    $("mt-name").textContent = p.name;
    $("mt-live").className = "live" + (p.connected ? "" : " off"); $("mt-live").innerHTML = "<i></i>" + (p.connected ? "Connected" : p.live ? "Offline" : "Not In Use");
    $("mt-model").textContent = (window.P3D_MODELS && P3D_MODELS[p.model] && P3D_MODELS[p.model].name) || "";
    $("mt-hours").textContent = Math.round(p.hours * 10) / 10;
    $("mt-fil").textContent = kg(gramsSince(p, 0));
    $("mt-since").textContent = r && r.setup ? md(r.setup) : "Not Yet";
    $("mt-src").textContent = sch.maker ? "From " + sch.maker + "'s guide for the " + ((window.P3D_MODELS && P3D_MODELS[p.model] && P3D_MODELS[p.model].name) || "printer") : "";
    $("mt-src").classList.toggle("hide", !sch.maker);
    $("mt-guide").classList.toggle("hide", !sch.fam);
    $("mt-off").classList.toggle("hide", !!r);
    $("mt-tasks").classList.toggle("hide", !r); $("mt-sum").classList.toggle("hide", !r);
    if (!r) { if (!editing && !adding && !$("m-setup").getAttribute("data-shown-" + p.id)) { $("m-setup").setAttribute("data-shown-" + p.id, "1"); openSetup(p); } return; }
    var rows = sch.tasks.map(function(t){ var own = r.tasks[t.id] || {}; return { t: t, own: own, s: status(t, own, p) }; })
      .concat((r.extra || []).map(function(x){ var t = T(x.id, "task", x.name, x.kind, x.n, ""); var own = r.tasks[x.id] || {}; own.every = { kind: x.kind, n: x.n }; return { t: t, own: own, s: status(t, own, p), extra: true }; }))
      .filter(function(x){ return !x.own.off; });
    rows.sort(function(a, b){ var o = {am: 0, so: 1, ok: 2, nd: 3}; return (o[a.s.cls] - o[b.s.cls]) || (b.s.p - a.s.p); });
    var key = JSON.stringify([p.id, rows.map(function(x){ return [x.t.id, x.s.pill, x.s.sub, x.s.bar]; })]);
    var n = { am: 0, so: 0, ok: 0 }; rows.forEach(function(x){ if (x.s.cls === "am") n.am++; else if (x.s.cls === "so") n.so++; else n.ok++; });
    $("mt-n-am").textContent = n.am; $("mt-n-so").textContent = n.so; $("mt-n-ok").textContent = n.ok;
    if (key === lastKey) return; lastKey = key;
    $("mt-list").innerHTML = rows.map(function(x){
      var due = x.s.cls === "am";
      return '<div class="tr' + (due ? " due" : "") + '"><div class="ci"><svg class="ic" viewBox="0 0 24 24" width="18" height="18">' + (I[x.t.icon] || I.task) + '</svg></div>' +
        '<div class="tx"><div class="n">' + esc(x.t.name) + '</div><div class="s">' + esc(x.s.sub) + '</div>' + (x.s.bar ? '<div class="bar"><i' + (due ? ' class="am"' : "") + ' style="width:' + x.s.bar + '%"></i></div>' : "") + '</div>' +
        '<div class="st2"><span class="pl ' + x.s.cls + '">' + esc(x.s.pill) + '</span></div>' +
        '<div class="acts"><div role="button" tabindex="0" class="btn" data-care="done" data-t="' + esc(x.t.id) + '">Mark Done</div>' + PEN.replace("%ID%", esc(x.t.id)) + '</div></div>';
    }).join("");
  }
  function openSetup(p){
    p = p || current(); if (!p) return;
    var fam = FAM[p.model], steps = HOURS_AT[fam === "x1" || fam === "h2" || fam === "x2d" ? fam : fam] || null, pics = window.P3D_PRINTERS || {};
    $("su-pic").innerHTML = pics[p.model] || "";
    $("su-name").textContent = p.name;
    $("su-steps").innerHTML = steps ? steps.map(function(x, i){ return '<div class="hs"><b>' + (i + 1) + '</b><span>' + esc(x[0]) + '<i>' + esc(x[1]) + '</i>' + esc(x[2]) + '</span></div>'; }).join("") :
      '<div class="hnote">If your printer\'s screen shows its total print time, type the hours below. If not, leave it at 0.</div>';
    $("su-lead").textContent = steps ? "Your printer keeps count. Here's where to find it:" : "";
    $("su-h").value = Math.round(p.hours);
    $("su-skip").textContent = load().printers[p.id] ? "Cancel" : "Skip";
    $("m-setup").setAttribute("data-id", p.id);
    $("m-setup").classList.remove("hide");
    setTimeout(function(){ $("su-h").focus(); $("su-h").select(); }, 0);
  }
  function saveSetup(skip){
    var id = $("m-setup").getAttribute("data-id"), p = printers().filter(function(x){ return x.id === id; })[0]; if (!p) return close();
    var m = load(), first = !m.printers[p.id], r = rec(m, p), h = parseFloat($("su-h").value);
    if (!skip && isFinite(h) && h >= 0 && h < 200000 && Math.abs(h - p.hours) >= 0.05) {
      if (p.live) fetch("/api/stats", {method: "POST", body: JSON.stringify({hours: h, prints: p.prints})});
      else P3DBridge.post("printed_other_totals", {id: p.id, hours: h, prints: p.prints});
    } else h = p.hours;
    if (first) {
      // Every task starts fresh today, from the hours the printer has now.
      r.setup = now();
      tasksFor(p.model, p.ams).tasks.forEach(function(t){ r.tasks[t.id] = { last: r.setup, hAt: h }; });
    } else {
      // New hours typed later: hour-based tasks keep how far along they were.
      var diff = h - p.hours; Object.keys(r.tasks).forEach(function(k){ if (r.tasks[k].hAt !== undefined) r.tasks[k].hAt += diff; });
    }
    store(m); close(); lastKey = ""; setTimeout(draw, 300);
  }
  function close(){ $("m-setup").classList.add("hide"); $("m-edit").classList.add("hide"); editing = null; adding = false; }
  var KINDS = [["time", "By Time"], ["hours", "By Hours"], ["grams", "By Filament"], ["need", "When Needed"]], ekind = "time";
  function unitFor(k){ return k === "time" ? "Days" : k === "hours" ? "Hours" : k === "grams" ? "kg" : ""; }
  function openEdit(id){
    var p = current(); if (!p) return;
    var m = load(), r = rec(m, p), sch = tasksFor(p.model, p.ams), t = sch.tasks.filter(function(x){ return x.id === id; })[0];
    var ex = (r.extra || []).filter(function(x){ return x.id === id; })[0];
    if (ex) t = T(ex.id, "task", ex.name, ex.kind, ex.n, "");
    adding = !id; editing = id || null;
    var own = (id && r.tasks[id]) || {}, e = ex ? { kind: ex.kind, n: ex.n } : own.every || (t ? { kind: t.kind, n: t.n } : { kind: "time", n: 30 });
    ekind = e.kind;
    $("ed-title").textContent = adding ? "ADD TASK" : "EDIT TASK";
    $("ed-name").textContent = t ? t.name : ""; $("ed-name").classList.toggle("hide", adding); $("ed-nin").classList.toggle("hide", !adding); $("ed-nin").value = "";
    $("ed-maker").textContent = t && !ex && t.every ? sch.maker + " says: " + t.every.toLowerCase() + "." : "How often it comes due.";
    $("ed-n").value = e.kind === "grams" ? e.n / 1000 : e.n || "";
    $("ed-last").value = own.last ? mdy(own.last) : mdy(now());
    $("ed-reset").classList.toggle("hide", adding || !!ex || !own.every);
    $("ed-remove").classList.toggle("hide", adding); $("ed-remove").textContent = ex ? "Delete This Task" : "Hide This Task"; $("ed-remove").removeAttribute("data-sure");
    drawKinds(); $("m-edit").classList.remove("hide");
  }
  function drawKinds(){
    $("ed-kinds").innerHTML = KINDS.map(function(k){ return '<div role="button" tabindex="0" class="sg' + (k[0] === ekind ? " on" : "") + '" data-care="kind" data-k="' + k[0] + '">' + k[1] + '</div>'; }).join("");
    $("ed-every").classList.toggle("hide", ekind === "need"); $("ed-unit").textContent = unitFor(ekind);
  }
  function parseDay(s){ var d = Date.parse(s); return isFinite(d) ? d / 1000 : NaN; }
  function saveEdit(){
    var p = current(); if (!p) return close();
    var m = load(), r = rec(m, p), n = parseFloat($("ed-n").value), last = parseDay($("ed-last").value);
    if (ekind !== "need" && !(isFinite(n) && n > 0)) { $("ed-n").focus(); return; }
    var nn = ekind === "grams" ? Math.round(n * 1000) : Math.round(n);
    if (!isFinite(last) || last > now() + DAY) last = now();
    if (adding) {
      var name = $("ed-nin").value.replace(/\s+/g, " ").trim().slice(0, 48); if (!name) { $("ed-nin").focus(); return; }
      var id = "x" + Math.round(now()); r.extra.push({ id: id, name: name, kind: ekind, n: nn }); r.tasks[id] = { last: last, hAt: p.hours };
    } else {
      var own = r.tasks[editing] || (r.tasks[editing] = {}), ex = r.extra.filter(function(x){ return x.id === editing; })[0];
      if (ex) { ex.kind = ekind; ex.n = nn; } else own.every = { kind: ekind, n: nn };
      if (Math.abs((own.last || 0) - last) > DAY / 2) own.last = last;
    }
    store(m); close(); lastKey = ""; draw();
  }
  function markDone(id){
    var p = current(); if (!p) return;
    var m = load(), r = rec(m, p); r.tasks[id] = r.tasks[id] || {}; r.tasks[id].last = now(); r.tasks[id].hAt = p.hours;
    store(m); lastKey = ""; draw();
  }

  // ---- Stats ----
  var sPick = "all", sMetric = "prints", lastStats = "";
  function drawStats(){
    if (!$("pg-stats")) return;
    var ps = printers(), pics = window.P3D_PRINTERS || {};
    $("stt-none").classList.toggle("hide", !!ps.length); $("stt-has").classList.toggle("hide", !ps.length);
    if (!ps.length) return;
    if (sPick !== "all" && !ps.some(function(p){ return p.id === sPick; })) sPick = "all";
    var sel = sPick === "all" ? ps : ps.filter(function(p){ return p.id === sPick; });
    var lib = {}; try { lib = JSON.parse((window.P3DHub && P3DHub.handle("GET", "/api/library", "").body) || "{}") || {}; } catch (e) {}
    var key = JSON.stringify([sPick, sMetric, sel.map(function(p){ return [p.id, p.hours, p.prints, p.failed, p.grams, p.log.length]; }), (lib.items || []).map(function(i){ return i.used; }), ps.length]);
    if (key === lastStats) return; lastStats = key;
    $("stt-seg").innerHTML = [["all", "All Printers"]].concat(ps.map(function(p){ return [p.id, p.name]; })).map(function(x){ return '<div role="button" tabindex="0" class="sg' + (x[0] === sPick ? " on" : "") + '" data-care="spick" data-id="' + esc(x[0]) + '">' + esc(x[1]) + '</div>'; }).join("");
    $("stt-seg").classList.toggle("hide", ps.length < 2);
    var prints = 0, failed = 0, hours = 0, since = now(), log = [];
    sel.forEach(function(p){ prints += p.prints; failed += Math.min(p.failed, p.prints); hours += p.hours; if (p.since) since = Math.min(since, p.since); log = log.concat(p.log.map(function(h){ var c = {}; for (var k in h) c[k] = h[k]; c.who = p.id; return c; })); });
    var grams = 0, money = 0, ppk = Number(lib.price_per_kg) || 0;
    sel.forEach(function(p){ grams += p.grams; }); money = grams / 1000 * ppk;
    var tp = tips(sel); ["prints", "hours", "fil"].forEach(function(k){ var q = $("stt-" + k + "-q"); if (q) q.setAttribute("data-qtip", k === "fil" ? tp.grams : tp[k]); });
    $("stt-prints").textContent = prints;
    $("stt-prints-s").innerHTML = '<b style="color:var(--tx-6ef09a)">' + (prints - failed) + ' Done</b> \u00b7 ' + failed + " Didn't Finish";
    $("stt-hours").innerHTML = Math.round(hours) + "<small>h</small>";
    var days = Math.max(1, (now() - since) / DAY), perDay = hours / days;
    $("stt-hours-s").textContent = perDay >= 1 ? "About " + Math.round(perDay) + " hours a day" : perDay > 0 ? "About " + Math.max(1, Math.round(perDay * 7)) + " hours a week" : "Nothing yet";
    $("stt-fil").innerHTML = grams >= 1000 ? (Math.round(grams / 100) / 10) + "<small>kg</small>" : Math.round(grams) + "<small>g</small>";
    $("stt-fil-s").textContent = money >= 1 ? "About $" + Math.round(money) + " of filament" : "Counted since " + md(since);
    $("stt-rate").innerHTML = prints ? Math.round((prints - failed) / prints * 100) + "<small>%</small>" : "\u2013";
    var recent = log.filter(function(h){ return h.end > now() - 30 * DAY; }), rd = recent.filter(function(h){ return h.result === "done"; }).length;
    $("stt-rate-s").textContent = recent.length ? rd + " of " + recent.length + " in the last 30 days" : "Prints that finished";
    // The last 12 weeks.
    var wk0 = new Date(); wk0.setHours(0, 0, 0, 0); wk0.setDate(wk0.getDate() - wk0.getDay()); var start = wk0.getTime() / 1000 - 11 * 7 * DAY, B = [];
    for (var i = 0; i < 12; i++) B.push({ t: start + i * 7 * DAY, v: 0 });
    log.forEach(function(h){ var k = Math.floor(((h.end || 0) - start) / (7 * DAY)); if (k >= 0 && k < 12) B[k].v += sMetric === "prints" ? 1 : sMetric === "hours" ? (Number(h.seconds) || 0) / 3600 : (Number(h.grams) || 0); });
    var mx = Math.max.apply(null, B.map(function(b){ return b.v; })) || 1;
    $("stt-ttl").textContent = sMetric === "prints" ? "Prints Per Week" : sMetric === "hours" ? "Hours Per Week" : "Filament Per Week";
    $("stt-mseg").innerHTML = [["prints", "Prints"], ["hours", "Hours"], ["grams", "Filament"]].map(function(x){ return '<div role="button" tabindex="0" class="sg' + (x[0] === sMetric ? " on" : "") + '" data-care="metric" data-m="' + x[0] + '">' + x[1] + '</div>'; }).join("");
    $("stt-bars").innerHTML = B.map(function(b, i){
      var v = sMetric === "grams" ? (b.v >= 1000 ? (Math.round(b.v / 100) / 10) + "k" : Math.round(b.v)) : sMetric === "hours" ? Math.round(b.v) : b.v;
      return '<div class="b' + (i === 11 ? " lo" : "") + '"><em>' + (b.v ? v : "") + '</em><i style="height:' + (b.v ? Math.max(3, Math.round(b.v / mx * 100)) : 0) + '%"></i><span>' + (i === 11 ? "This Week" : i % 2 === 0 ? md(b.t) : "") + '</span></div>';
    }).join("");
    $("stt-empty").classList.toggle("hide", !!log.length);
    var th = ps.reduce(function(a, p){ return a + p.hours; }, 0) || 1;
    $("stt-byp").innerHTML = ps.map(function(p){
      var g = p.log.reduce(function(a, h){ return a + (Number(h.grams) || 0); }, 0);
      return '<div class="pp"><div class="pic">' + (pics[p.model] || "") + '</div><div class="tx"><div class="n">' + esc(p.name) + '</div><div class="s">' + p.prints + " prints \u00b7 " + Math.round(p.hours) + " h" + (g ? " \u00b7 " + kg(g) : "") + '</div><div class="share"><i style="width:' + Math.round(p.hours / th * 100) + '%"></i></div></div></div>';
    }).join("");
    var top = (lib.items || []).filter(function(i){ return Number(i.used) > 0; }).sort(function(a, b){ return b.used - a.used; }).slice(0, 4), tmax = top.length ? top[0].used : 1;
    $("stt-cols").innerHTML = top.length ? top.map(function(i){ return '<div class="cl"><span class="sw" style="background:' + esc(i.color || "#888") + '"></span><span class="nm">' + esc(i.name + (i.material && i.name.indexOf(i.material) < 0 ? " " + i.material : "")) + '</span><span class="ln"><i style="width:' + Math.round(i.used / tmax * 100) + '%"></i></span><span class="g">' + kg(i.used) + '</span></div>'; }).join("")
      : '<div class="s" style="font-size:12px;color:var(--mu)">Spools from your Filament Library show here once they have been printed with.</div>';
  }

  function draw(){
    if ($("pg-maint") && $("pg-maint").classList.contains("on")) drawMaint();
    if ($("pg-stats") && $("pg-stats").classList.contains("on")) drawStats();
  }
  // Home shows the Usage numbers and the top of the Maintenance list from the same data.
  function summary(n){
    var p = printers().filter(function(x){ return x.live; })[0]; if (!p) return null;
    var r = load().printers[p.id], sch = tasksFor(p.model, p.ams);
    if (!r) return { name: p.name, setup: false, due: 0, rows: [] };
    var rows = sch.tasks.map(function(t){ var own = (r.tasks || {})[t.id] || {}; return { t: t, own: own, s: status(t, own, p) }; })
      .concat((r.extra || []).map(function(x){ var own = (r.tasks || {})[x.id] || {}; own.every = { kind: x.kind, n: x.n }; return { t: T(x.id, "task", x.name, x.kind, x.n, ""), own: own, s: status(T(x.id, "task", x.name, x.kind, x.n, ""), own, p) }; }))
      .filter(function(x){ return !x.own.off; });
    rows.sort(function(a, b){ var o = {am: 0, so: 1, ok: 2, nd: 3}; return (o[a.s.cls] - o[b.s.cls]) || (b.s.p - a.s.p); });
    return { name: p.name, setup: true, due: rows.filter(function(x){ return x.s.cls === "am"; }).length,
      rows: rows.slice(0, n || 3).map(function(x){ return { icon: I[x.t.icon] || I.task, name: x.t.name, every: every(x.t, x.own).every, pill: x.s.pill, cls: x.s.cls }; }) };
  }
  function totals(){
    var ps = printers(), lib = {}, g = 0;
    try { lib = JSON.parse((window.P3DHub && P3DHub.handle("GET", "/api/library", "").body) || "{}") || {}; } catch (e) {}
    ps.forEach(function(p){ g += p.grams; });
    var t = { prints: ps.reduce(function(a, p){ return a + p.prints; }, 0), hours: ps.reduce(function(a, p){ return a + p.hours; }, 0), grams: g };
    t.tips = tips(ps);
    return t;
  }
  // The words behind the "?" next to Prints, Print Hours and Filament: since when each one is counted.
  function tips(ps){
    var since = 0, typed = false;
    ps.forEach(function(p){ if (p.since && (!since || p.since < since)) since = p.since; if (p.lifetime) typed = true; });
    var d = since ? mdy(since) : mdy(now());
    var counted = "PRINT3D started counting on " + d + ", when it first connected to " + (ps.length > 1 ? "your printers" : "your printer") + ".";
    var own = typed ? "Includes the totals you typed in from your printer's screen. " + counted : counted;
    return { prints: own, hours: own, grams: counted + " Filament used before then isn't included." };
  }
  // One floating label for every [data-qtip] on the page, so a card's edges never cut it off.
  (function(){
    var box = null;
    function show(el){
      if (!box) { box = document.createElement("div"); box.style.cssText = "position:fixed;z-index:9999;max-width:240px;padding:9px 11px;border-radius:10px;background:rgba(24,24,26,.97);border:1px solid rgba(255,255,255,.12);color:#eee;font:12px/1.4 Inter,sans-serif;box-shadow:0 8px 24px rgba(0,0,0,.4);pointer-events:none"; document.body.appendChild(box); }
      box.textContent = el.getAttribute("data-qtip") || ""; box.style.display = "block";
      var r = el.getBoundingClientRect(), w = box.offsetWidth, h = box.offsetHeight;
      var x = Math.min(window.innerWidth - w - 8, Math.max(8, r.left + r.width / 2 - w / 2)), y = r.top - h - 8;
      if (y < 8) y = r.bottom + 8;
      box.style.left = x + "px"; box.style.top = y + "px";
    }
    document.addEventListener("mouseover", function(e){ var el = e.target.closest && e.target.closest("[data-qtip]"); if (el) show(el); });
    document.addEventListener("mouseout", function(e){ var el = e.target.closest && e.target.closest("[data-qtip]"); if (el && box && !el.contains(e.relatedTarget)) box.style.display = "none"; });
    var st = document.createElement("style");
    st.textContent = ".qi{display:inline-flex;align-items:center;justify-content:center;width:13px;height:13px;margin-left:5px;border-radius:50%;border:1px solid currentColor;font:600 9px/1 Inter,sans-serif;opacity:.55;cursor:help;vertical-align:1px}.qi:hover{opacity:1}";
    document.head.appendChild(st);
  })();
  window.P3DCare = { summary: summary, totals: totals, tips: function(){ return tips(printers()); } };
  var inSettings = !!$("pg-maint");
  window.P3DCareDraw = function(){ lastKey = ""; lastStats = ""; if (window.P3DBridge) P3DBridge.post("printed_recent", {}); draw(); };
  if (!inSettings) return;
  setInterval(function(){ if (!document.hidden) draw(); }, 3000);
  setTimeout(function(){ if (window.P3DCareDraw) P3DCareDraw(); }, 600);
  document.addEventListener("click", function(e){
    var a = e.target.closest("[data-care]");
    if (!a) { if (menuOpen && !e.target.closest("#mt-pick")) { menuOpen = false; drawMaint(); } if (e.target.classList && e.target.classList.contains("modal") && (e.target.id === "m-edit" || e.target.id === "m-setup")) close(); return; }
    var c = a.getAttribute("data-care");
    if (c === "menu") { menuOpen = !menuOpen; drawMaint(); }
    else if (c === "pick") { pick = a.getAttribute("data-id"); menuOpen = false; lastKey = ""; drawMaint(); }
    else if (c === "setup") openSetup();
    else if (c === "setup-save") saveSetup(false);
    else if (c === "setup-skip") { if (load().printers[$("m-setup").getAttribute("data-id")]) close(); else saveSetup(true); }
    else if (c === "done") markDone(a.getAttribute("data-t"));
    else if (c === "edit") openEdit(a.getAttribute("data-t"));
    else if (c === "add") openEdit("");
    else if (c === "kind") { ekind = a.getAttribute("data-k"); drawKinds(); }
    else if (c === "edit-save") saveEdit();
    else if (c === "edit-cancel") close();
    else if (c === "edit-reset") { var p = current(), m = load(), r = rec(m, p); if (r.tasks[editing]) delete r.tasks[editing].every; store(m); close(); lastKey = ""; draw(); }
    else if (c === "edit-remove") {
      if (!a.getAttribute("data-sure")) { a.setAttribute("data-sure", "1"); a.textContent = "Press Again To Confirm"; return; }
      var p2 = current(), m2 = load(), r2 = rec(m2, p2);
      if (r2.extra.some(function(x){ return x.id === editing; })) { r2.extra = r2.extra.filter(function(x){ return x.id !== editing; }); delete r2.tasks[editing]; }
      else { r2.tasks[editing] = r2.tasks[editing] || {}; r2.tasks[editing].off = true; }
      store(m2); close(); lastKey = ""; draw();
    }
    else if (c === "showall") { var p3 = current(), m3 = load(), r3 = rec(m3, p3); Object.keys(r3.tasks).forEach(function(k){ delete r3.tasks[k].off; }); store(m3); lastKey = ""; draw(); }
    else if (c === "guide") { var p4 = current(); if (p4) P3DBridge.post("printed_maint_guide", {guide: FAM[p4.model] || ""}); }
    else if (c === "cfsguide") P3DBridge.post("printed_maint_guide", {guide: "cfs"});
    else if (c === "spick") { sPick = a.getAttribute("data-id"); lastStats = ""; drawStats(); }
    else if (c === "metric") { sMetric = a.getAttribute("data-m"); lastStats = ""; drawStats(); }
    else if (c === "earlier") { var ps = printers(), p5 = sPick !== "all" ? ps.filter(function(x){ return x.id === sPick; })[0] : ps[0]; if (p5) { pick = p5.id; openSetup(p5); } }
  });
  document.addEventListener("keydown", function(e){
    if (e.key === "Escape") close();
    if (e.key === "Enter" && !$("m-setup").classList.contains("hide")) saveSetup(false);
    else if (e.key === "Enter" && !$("m-edit").classList.contains("hide")) saveEdit();
  });
})();
