// printed desktop: what the Printer page adds to the phone's screen.
//   - "Printing now" (job, percent, time left, layer, done at) above the fans
//   - the filament box card: one tile per slot, with what the printer reports is loaded
//   - the Connect Your Printer screen, shown until a printer has been set up
(function () {
  "use strict";
  var LAB = "font-family:Michroma,Outfit,sans-serif;font-size:11px;letter-spacing:.14em;text-transform:uppercase;color:#A3A9AD";
  var NUM = "font-family:Michroma,Outfit,sans-serif";
  function el(html) { var d = document.createElement("div"); d.innerHTML = html; return d.firstElementChild; }
  function esc(s) { return String(s == null ? "" : s).replace(/[&<>"']/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]; }); }
  function safeColor(c) { return /^#[0-9A-Fa-f]{6}$/.test(c || "") ? c : "#3a3d40"; }

  // ---------- Printing now ----------
  var now = null;
  function buildNow() {
    var fans = document.getElementById("fans");
    if (!fans || now) return;
    now = el('<div id="p3-now" style="display:none;flex-direction:column;gap:8px;padding:14px 0 12px;border-top:1px solid rgba(255,255,255,0.08)">' +
      '<div style="display:flex;align-items:baseline;justify-content:space-between"><span id="p3-now-lab" style="' + LAB + ';color:#5BE38A">Printing now</span><span id="p3-now-plate" style="' + LAB + '"></span></div>' +
      '<div style="display:flex;align-items:flex-end;justify-content:space-between;gap:12px"><span id="p3-now-job" style="font-family:Outfit,Inter,sans-serif;font-size:17px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;min-width:0"></span>' +
      '<span style="' + NUM + ';font-size:30px;line-height:1;color:#5BE38A;flex:none"><span id="p3-now-pct">0</span><span style="font-family:Inter,sans-serif;font-size:16px;font-weight:500">%</span></span></div>' +
      '<div style="height:6px;border-radius:9px;background:rgba(255,255,255,0.08);overflow:hidden"><div id="p3-now-bar" style="height:100%;width:0;border-radius:9px;background:#5BE38A"></div></div>' +
      '<div style="display:grid;grid-template-columns:repeat(3,1fr);text-align:center;padding-top:6px">' +
      '<div><div style="' + LAB + '">Time left</div><div id="p3-now-left" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div>' +
      '<div><div style="' + LAB + '">Layer</div><div id="p3-now-layer" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div>' +
      '<div><div style="' + LAB + '">Done at</div><div id="p3-now-done" style="' + NUM + ';font-size:15px;margin-top:6px"></div></div></div></div>');
    fans.parentNode.insertBefore(now, fans);
    var pt = document.getElementById("ptotals");
    if (pt) pt.style.display = "none";   // hours and print counts live in Settings on the desktop
  }
  function mins(m) { m = Math.max(0, Math.round(m)); return m >= 60 ? Math.floor(m / 60) + "h " + (m % 60) + "m" : m + "m"; }
  function set(id, text) { var e = document.getElementById(id); if (e && e.textContent !== text) e.textContent = text; }
  function showNow(s) {
    if (!now) return;
    var active = s && s.connected && s.job && (s.phase === "printing" || s.state === "RUNNING" || s.state === "PAUSE" || s.state === "PREPARE");
    now.style.display = active ? "flex" : "none";
    document.body.classList.toggle("p3-busy", !!active);   // the printer drawing makes room (desktop.css)
    if (!active) return;
    set("p3-now-lab", s.state === "PAUSE" ? "Paused" : "Printing now");
    set("p3-now-plate", s.plates > 1 ? "Plate " + s.plate + " of " + s.plates : "");
    set("p3-now-job", s.job);
    var pct = Math.max(0, Math.min(100, Math.round(s.percent || 0)));
    set("p3-now-pct", String(pct));
    document.getElementById("p3-now-bar").style.width = pct + "%";
    var left = typeof s.remaining_min === "number" ? s.remaining_min : null;
    set("p3-now-left", left == null ? "" : mins(left));
    set("p3-now-layer", s.total_layers ? s.layer + " / " + s.total_layers : "");
    set("p3-now-done", left == null ? "" : new Date(Date.now() + left * 60000).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" }));
  }

  // ---------- filament box ----------
  var lastBox = "";
  function showBox(s) {
    var card = document.getElementById("recent-card");
    if (!card) return;
    var slots = (s && s.connected && Array.isArray(s.ams)) ? s.ams : [], ext = s && s.connected ? s.ext : null;
    if (!slots.length && !ext) { if (lastBox !== "none") { card.style.display = "none"; lastBox = "none"; } return; }
    var key = JSON.stringify([slots, ext, s.ams_env]);
    if (key === lastBox) return;
    lastBox = key;
    var tiles = "", activeText = "";
    slots.forEach(function (a) {
      var on = !!a.active, empty = !a.type;
      if (on) activeText = a.slot + " · " + (a.type || "");
      tiles += '<div style="flex:1;min-width:0;display:flex;flex-direction:column;align-items:center;gap:6px;padding:12px 6px;border-radius:16px;background:' + (on ? "rgba(91,227,138,0.07)" : "rgba(0,0,0,0.28)") + ';border:1px solid ' + (on ? "rgba(91,227,138,0.7)" : "rgba(255,255,255,0.10)") + '">' +
        (empty ? '<span style="width:30px;height:30px;border-radius:50%;border:2px dashed rgba(255,255,255,0.28)"></span>' :
          '<span style="width:30px;height:30px;border-radius:50%;background:' + safeColor(a.color) + ';border:2px solid rgba(255,255,255,0.28);box-shadow:inset 0 0 0 6px rgba(0,0,0,0.25)"></span>') +
        '<span style="' + NUM + ';font-size:11px;letter-spacing:.08em;color:' + (on ? "#5BE38A" : "#F4F5F5") + '">' + esc(a.slot) + '</span>' +
        '<span style="font-size:11.5px;color:#A3A9AD;line-height:1.3;text-align:center">' + (empty ? "Empty" : esc(a.type)) + (typeof a.remain === "number" ? "<br>" + Math.round(a.remain) + "%" : "") + '</span></div>';
    });
    tiles += '<div style="flex:1;min-width:0;display:flex;flex-direction:column;align-items:center;gap:6px;padding:12px 6px;border-radius:16px;background:rgba(0,0,0,0.28);border:1px dashed rgba(255,255,255,0.18)">' +
      (ext && ext.type ? '<span style="width:30px;height:30px;border-radius:50%;background:' + safeColor(ext.color) + ';border:2px solid rgba(255,255,255,0.28);box-shadow:inset 0 0 0 6px rgba(0,0,0,0.25)"></span>' :
        '<span style="width:30px;height:30px;border-radius:50%;border:2px dashed rgba(255,255,255,0.28)"></span>') +
      '<span style="' + NUM + ';font-size:11px;letter-spacing:.08em">EXT</span><span style="font-size:11.5px;color:#A3A9AD;line-height:1.3;text-align:center">' + (ext && ext.type ? esc(ext.type) : "Spool<br>holder") + '</span></div>';
    var hum = s.ams_env && typeof s.ams_env.humidity === "number" ? '<span style="' + LAB + ';margin-left:auto">Humidity <span style="color:#5BE38A">' + Math.round(s.ams_env.humidity) + '<span style="font-family:Inter,sans-serif">%</span></span></span>' : "";
    card.innerHTML = '<div style="display:flex;align-items:center;gap:10px"><span style="' + LAB + '">' + (slots.length ? "Filament box" : "Filament") + '</span>' + hum + '</div>' +
      '<div style="display:flex;gap:8px">' + tiles + '</div>' +
      (activeText ? '<div style="font-size:13px;color:#F4F5F5">In use: ' + esc(activeText) + '</div>' : "");
    card.style.display = "flex";
    card.style.flex = "none";
    card.style.gap = "14px";
  }

  // ---------- Live View ----------
  // The printer's camera in place of the drawing. The video is a stream of pictures the app
  // serves on this computer (info.camera); the app says how the camera is doing when asked.
  var live = false, camSrcAt = 0, camLive = false;
  function drawing() { return document.querySelector('section[aria-label="Printer view"]>div[style*="position: relative"]'); }
  function camStart() {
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
    if (on) { camLive = false; showCam("Connecting to the camera"); camStart(); window.P3DBridge.post("printed_camera"); }
    else { box.classList.remove("full"); img.removeAttribute("src"); }
  }
  function showCam(note) {
    document.getElementById("p3-cam-note").style.display = note ? "flex" : "none";
    document.getElementById("p3-cam-note").textContent = note || "";
    document.getElementById("p3-cam-tag").style.display = note ? "none" : "inline-flex";
    document.getElementById("p3-cam-img").style.visibility = note ? "hidden" : "visible";
  }
  window.P3DCamera = function (m) {
    if (!live) return;
    var img = document.getElementById("p3-cam-img");
    camLive = !!m.live;
    if (camLive && img.naturalWidth > 0) showCam("");
    else showCam(m.note || "Connecting to the camera");
    // No pictures arriving on this connection: open it again, but not more than every few seconds.
    if ((!camLive || !(img.naturalWidth > 0)) && Date.now() - camSrcAt > 6000) camStart();
  };
  function buildLive() {
    var state = document.getElementById("pstate"), d = drawing();
    if (!state || !d || document.getElementById("p3-live")) return;
    var b = el('<button type="button" id="p3-live" aria-pressed="false" aria-label="Live View"><svg aria-hidden="true" width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="7" width="12" height="10" rx="2.5"/><path d="M15 10.5l5-2.5v8l-5-2.5"/></svg>Live View</button>');
    state.parentNode.insertBefore(b, state.nextSibling);
    state.parentNode.style.alignItems = "center";
    var box = el('<div id="p3-cam"><img id="p3-cam-img" alt="Live view of the printer"><div id="p3-cam-note"></div><span id="p3-cam-tag"><i></i>Live</span>' +
      '<button type="button" id="p3-cam-full" aria-label="Full screen"><svg aria-hidden="true" width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/></svg></button></div>');
    d.parentNode.insertBefore(box, d);
    b.addEventListener("click", function () { setLive(!live); });
    document.getElementById("p3-cam-full").addEventListener("click", function () { box.classList.toggle("full"); });
    document.addEventListener("keydown", function (e) { if (e.key === "Escape") box.classList.remove("full"); });
    setInterval(function () { if (live && window.P3DBridge) window.P3DBridge.post("printed_camera"); }, 1500);
  }

  function poll() {
    fetch("/api/state", { cache: "no-store" }).then(function (r) { return r.json(); }).then(function (s) { showNow(s); showBox(s); }).catch(function () {});
  }

  // ---------- Connect Your Printer ----------
  var CSS = '#p3-connect{position:fixed;inset:0;z-index:200;display:none;align-items:center;justify-content:center;background:#050607;' +
    'background-image:radial-gradient(700px 500px at 60% 55%,rgba(91,227,138,0.07),transparent 70%),radial-gradient(600px 420px at 100% 100%,rgba(255,138,61,0.05),transparent 70%);font-family:Inter,sans-serif;color:#F4F5F5;overflow:auto}' +
    '#p3-connect .box{margin:auto;min-height:0!important;width:520px;text-align:center;display:flex;flex-direction:column;align-items:center;gap:13px!important;padding:14px 0}' +
    '#p3-connect .hero{font-family:Michroma,sans-serif;font-size:21px;letter-spacing:.06em;line-height:1.35}' +
    '#p3-connect .ld{font-size:14px;color:#A3A9AD;line-height:1.5;text-wrap:balance;max-width:460px}' +
    '#p3-connect .pick{font-family:Michroma,sans-serif;font-size:9.5px;letter-spacing:.16em;text-transform:uppercase;color:#5BE38A;margin-bottom:-4px}' +
    '#p3-connect .tiles{display:grid;grid-template-columns:1fr 1fr;gap:10px;width:100%}' +
    '#p3-connect .tile{border-radius:16px;padding:10px;background:rgba(255,255,255,0.045);border:1px solid rgba(255,255,255,0.10);display:flex;align-items:center;justify-content:center;gap:10px;cursor:pointer;font-size:14px;font-weight:600}' +
    '#p3-connect .tile svg{width:54px;height:54px}' +
    '#p3-connect .tile.on{border-color:rgba(91,227,138,0.75);background:rgba(91,227,138,0.07)}' +
    '#p3-connect .hs{display:flex;gap:12px;align-items:center;padding:10px 14px;border-radius:16px;background:rgba(0,0,0,0.28);font-size:13.5px;text-align:left;width:100%}' +
    '#p3-connect .hs b{width:22px;height:22px;border-radius:50%;display:grid;place-items:center;flex-shrink:0;font-family:Michroma,sans-serif;font-size:10px;font-weight:400;color:#5BE38A;border:1px solid rgba(91,227,138,.55)}' +
    '#p3-connect .row{display:grid;grid-template-columns:1fr 1fr;gap:10px;width:100%}' +
    '#p3-connect label{display:flex;flex-direction:column;gap:6px;text-align:left;font-size:12px;color:#A3A9AD}' +
    '#p3-connect input{height:44px;border-radius:12px;border:1px solid rgba(255,255,255,0.14);background:rgba(0,0,0,0.28);color:#F4F5F5;font-family:Inter,sans-serif;font-size:15px;padding:0 12px;outline:none;-webkit-user-select:text;user-select:text;width:100%;box-sizing:border-box}' +
    '#p3-connect input:focus{border-color:rgba(91,227,138,0.6)}' +
    '#p3-connect .warn{width:100%;text-align:left;border-radius:16px;border:1px solid rgba(255,154,77,0.45);background:rgba(255,154,77,0.07);padding:10px 14px;font-size:12.5px;color:#FFD2B0;line-height:1.45;box-sizing:border-box}' +
    '#p3-connect .err{width:100%;text-align:left;border-radius:14px;border:1px solid rgba(255,107,94,0.5);background:rgba(255,107,94,0.08);padding:10px 14px;font-size:13px;color:#FFB4AC;line-height:1.45;box-sizing:border-box}' +
    '#p3-connect .go{height:50px;padding:0 30px;border-radius:999px;display:inline-flex;align-items:center;gap:10px;font-size:15.5px;font-weight:600;color:#03140A;background:linear-gradient(180deg,#74F2A2,#4FDB82);box-shadow:inset 0 1px 0 rgba(255,255,255,.45),0 0 0 1px rgba(91,227,138,.9),0 10px 30px rgba(91,227,138,.28);cursor:pointer;border:none;font-family:Inter,sans-serif}' +
    '#p3-connect .go.off{opacity:.4;pointer-events:none}' +
    '#p3-connect .msg{font-size:13px;color:#A3A9AD;min-height:18px}' +
    '#p3-connect.pickonly .ld,#p3-connect.pickonly .hs,#p3-connect.pickonly .row,#p3-connect.pickonly .warn{display:none}';
  var MODELS = [["x2d", "Bambu Lab X2D"], ["a1mini", "Bambu Lab A1 mini"]];
  var ov = null, model = "", busy = false, everConnected = false, pickOnly = false;
  // Tell the app which printer it is, then load the page again so it draws that printer. The
  // pause lets the message reach the app before the page goes away.
  function finish() {
    fetch("/api/setup/finish", { method: "POST", body: JSON.stringify({ model: model, ams: model === "x2d" }) })
      .then(function () { setTimeout(function () { location.reload(); }, 500); });
  }

  function buildConnect() {
    var st = document.createElement("style"); st.textContent = CSS; document.head.appendChild(st);
    var tiles = MODELS.map(function (m) { return '<div role="button" class="tile" data-model="' + m[0] + '">' + ((window.P3D_PRINTERS || {})[m[0]] || "") + '<span>' + m[1] + '</span></div>'; }).join("");
    ov = el('<div id="p3-connect"><div class="box">' +
      '<div class="hero">CONNECT YOUR PRINTER</div>' +
      '<div class="ld">Two switches on the printer\'s screen, then type the address and code it shows.</div>' +
      '<div class="pick">Which printer is it?</div><div class="tiles">' + tiles + '</div>' +
      '<div class="hs"><b>1</b>Settings, then Network, then turn on LAN Only Mode</div>' +
      '<div class="hs"><b>2</b>Turn on Developer Mode</div>' +
      '<div class="row"><label>Printer address<input id="p3-host" autocomplete="off" spellcheck="false" placeholder="10.0.0.25"></label>' +
      '<label>Access code<input id="p3-code" type="password" autocomplete="off" spellcheck="false"></label></div>' +
      '<div class="warn">LAN Only Mode turns off Bambu\'s own app and cloud for this printer. printed works on your home network instead.</div>' +
      '<div class="err" id="p3-err" style="display:none"></div>' +
      '<button class="go off" id="p3-go">Connect</button><div class="msg" id="p3-msg"></div></div></div>');
    document.body.appendChild(ov);
    ov.addEventListener("click", function (e) {
      var t = e.target.closest(".tile");
      if (t) { model = t.getAttribute("data-model"); var all = ov.querySelectorAll(".tile"); for (var i = 0; i < all.length; i++) all[i].classList.toggle("on", all[i] === t); refresh(); }
    });
    ["p3-host", "p3-code"].forEach(function (id) { document.getElementById(id).addEventListener("input", refresh); });
    document.getElementById("p3-go").addEventListener("click", connect);
    refresh();
    ov.addEventListener("keydown", function (e) { if (e.key === "Enter") connect(); });
  }
  function refresh() {
    var host = document.getElementById("p3-host").value.trim(), code = document.getElementById("p3-code").value.trim();
    var ok = pickOnly ? !!model : (model && host && code.length >= 6 && !busy);
    document.getElementById("p3-go").classList.toggle("off", !ok);
    if (pickOnly) { document.getElementById("p3-msg").textContent = ""; return; }
    // Say what is still missing, so a greyed-out button is never a puzzle.
    if (!busy) document.getElementById("p3-msg").textContent = ok ? "" : (!model ? "Pick your printer above." : !host ? "Type the printer's address." : "Type the access code.");
  }
  function error(text) { var e = document.getElementById("p3-err"); e.textContent = text || ""; e.style.display = text ? "block" : "none"; }
  function connect() {
    if (pickOnly) { if (model) finish(); return; }
    if (busy || !model) return;
    error("");
    fetch("/api/setup/connect", { method: "POST", body: JSON.stringify({ host: document.getElementById("p3-host").value, code: document.getElementById("p3-code").value }) })
      .then(function (r) { return r.json().then(function (d) { if (!r.ok) { error(d.error); return; } busy = true; refresh(); document.getElementById("p3-msg").textContent = "Connecting to the printer"; }); });
  }
  function onLink(link, info) {
    if (!ov) return;
    if (link.state === "connected") {
      if (busy) { busy = false; finish(); }
      everConnected = true;
      document.getElementById("p3-code").value = "";
    }
    if (link.state === "failed" && busy) { busy = false; error(link.error); document.getElementById("p3-msg").textContent = ""; refresh(); }
    // Shown until a printer is set up, and again if the saved one has never answered this session
    // with an access code problem, so the code can be typed again.
    var show = !link.configured || busy || (!everConnected && link.state === "failed" && /access code/i.test(link.error || ""));
    if (show && !link.configured === false && !busy && link.state === "failed") { error(link.error); if (info && info.host) document.getElementById("p3-host").value = info.host; if (info && info.model) { model = info.model; var all = ov.querySelectorAll(".tile"); for (var i = 0; i < all.length; i++) all[i].classList.toggle("on", all[i].getAttribute("data-model") === model); } }
    // Connected, but the app does not know which printer it is (an earlier setup was cut short).
    pickOnly = !show && link.configured && link.state === "connected" && !(info && info.model);
    ov.classList.toggle("pickonly", pickOnly);
    ov.querySelector(".hero").textContent = pickOnly ? "WHICH PRINTER IS IT?" : "CONNECT YOUR PRINTER";
    ov.querySelector(".pick").style.display = pickOnly ? "none" : "";
    document.getElementById("p3-go").textContent = pickOnly ? "Continue" : "Connect";
    if (pickOnly) refresh();
    ov.style.display = (show || pickOnly) ? "flex" : "none";
  }

  function start() {
    buildNow();
    buildLive();
    buildConnect();
    if (window.P3DBridge) window.P3DBridge.watch(onLink);
    poll();
    setInterval(poll, 1500);
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start); else start();
})();
