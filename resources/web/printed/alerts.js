// printed desktop: alerts. A chip beside the printer's state ("3 Alerts" / "All Clear") and
// the panel it opens, the same panel as the phone app's (web/index.html): what each alert is,
// when it started, Clear (hidden until the printer stops reporting it), Ignore (gone for good,
// never for serious ones), Clear All. Nothing here is sent to the printer.
(function () {
  "use strict";
  var COL = { serious: "var(--dt-ff6b5e)", warning: "var(--dt-f5b759)", info: "var(--dt-f5b759)" };
  var CSS = '#al-dim{position:fixed;inset:0;z-index:140;background:var(--sc-k-350);opacity:0;pointer-events:none;transition:opacity .22s ease}' +
    '#al-dim.on{opacity:1;pointer-events:auto}' +
    '#al{position:fixed;z-index:141;top:12px;bottom:12px;right:12px;width:380px;display:flex;flex-direction:column;box-sizing:border-box;' +
    'background:linear-gradient(160deg,var(--bg-1e2123-985),var(--bg-111315-990));border:1px solid var(--bd-w-100);border-radius:26px;' +
    'box-shadow:inset 0 1px 0 var(--sh-w-140),0 20px 60px var(--sh-k-600);transform:translateX(calc(100% + 40px));transition:transform .24s ease-out;visibility:hidden;color:var(--tx-f4f5f5);font-family:Inter,system-ui,sans-serif}' +
    '#al.on{transform:none;visibility:visible}' +
    '#al-head{flex:none;display:flex;align-items:center;justify-content:space-between;padding:20px 18px 14px 22px}' +
    '#al-title{margin:0;font-weight:400;font-family:Michroma,Outfit,sans-serif;font-size:15px;letter-spacing:0.14em;text-transform:uppercase;display:flex;align-items:baseline;gap:12px}' +
    '#al-x{width:36px;height:36px;border-radius:999px;border:1px solid var(--bd-w-140);background:var(--bg-w-060);color:var(--tx-f4f5f5);display:grid;place-items:center;cursor:pointer;padding:0}' +
    '#al-list{flex:1 1 auto;min-height:0;overflow-y:auto;padding:0 14px 6px;display:flex;flex-direction:column;gap:12px}' +
    '#al-list::-webkit-scrollbar{width:0}' +
    '.al-card{border-radius:22px;padding:16px 18px;border:1px solid var(--bd-w-100);background:var(--bg-w-040);box-shadow:inset 0 1px 0 var(--sh-w-060);display:grid;grid-template-columns:10px 1fr auto;column-gap:12px;row-gap:4px;align-items:baseline}' +
    '.al-dot{width:9px;height:9px;border-radius:50%;align-self:center}' +
    '.al-t{font-size:15px;font-weight:600;line-height:1.3;text-wrap:balance}' +
    '.al-when{font-size:12px;color:var(--tx-a3a9ad);white-space:nowrap}' +
    '.al-d{grid-column:2/4;font-size:13.5px;line-height:1.45;color:var(--tx-a3a9ad);text-wrap:balance}' +
    '.al-code{grid-column:2/4;font-size:11.5px;color:var(--tx-6f767b);margin-top:2px}' +
    '.al-b{grid-column:2/4;display:flex;gap:8px;margin-top:10px}' +
    '.al-b button,#al-all{min-height:36px;padding:0 17px;border-radius:12px;border:1px solid var(--bd-w-140);background:var(--bg-w-070);color:var(--tx-f4f5f5);font:500 13px Inter,system-ui,sans-serif;cursor:pointer}' +
    '#al-foot{flex:none;display:flex;gap:10px;padding:12px 14px 16px}' +
    '#al-foot button{flex:1;min-height:46px;border-radius:16px;font:600 15px Inter,system-ui,sans-serif;cursor:pointer}' +
    '#al-all{font-size:15px!important;font-weight:500!important}' +
    '#al-done{background:var(--bg-5be38a-140);border:1px solid var(--bd-5be38a-600);color:var(--tx-6ef09a)}' +
    '#al-empty{display:flex;flex-direction:column;align-items:center;gap:10px;padding:34px 20px 30px;text-align:center}' +
    '#al-empty b{font-family:Michroma,Outfit,sans-serif;font-weight:400;font-size:14px;letter-spacing:0.14em;text-transform:uppercase;color:var(--tx-5be38a)}' +
    '#al-empty span{font-size:13.5px;color:var(--tx-a3a9ad)}' +
    '.al-b button:disabled,#al-all:disabled{opacity:0.4;cursor:default}' +
    '#al-chip{margin-left:auto;margin-right:12px;align-self:center;min-height:26px;padding:0 11px;border-radius:999px;border:0;background:var(--bg-w-080);color:var(--tx-f4f5f5);display:none;align-items:center;gap:6px;font:500 12px Inter,system-ui,sans-serif;cursor:pointer;white-space:nowrap}' +
    '#al-chip:disabled{cursor:default;color:var(--tx-a3a9ad)}' +
    '@media(prefers-reduced-motion:reduce){#al,#al-dim{transition:none}}';
  var CHECK = '<svg aria-hidden="true" width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="var(--tx-5be38a)" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><circle cx="8" cy="8" r="6.5"></circle><path d="M5 8.2 L7.2 10.4 L11 6"></path></svg>';
  var CROSS = '<svg aria-hidden="true" width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="var(--tx-ff6b5e)" stroke-width="1.4" stroke-linecap="round"><circle cx="8" cy="8" r="6.5"></circle><path d="M5.6 5.6 L10.4 10.4 M10.4 5.6 L5.6 10.4"></path></svg>';
  function $(id) { return document.getElementById(id); }
  function esc(s) { return String(s == null ? "" : s).replace(/[&<>"]/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]; }); }
  function when(t) {
    if (!t) return "";
    var a = Date.now() / 1000 - t;
    if (a < 120) return "now";
    if (a < 3600) return Math.round(a / 60) + " min ago";
    var d = new Date(t * 1000), n = new Date(), y = new Date(n.getFullYear(), n.getMonth(), n.getDate() - 1);
    if (d.toDateString() === n.toDateString()) return Math.round(a / 3600) + " h ago";
    if (d.toDateString() === y.toDateString()) return "Yesterday";
    return a < 6 * 86400 ? d.toLocaleDateString([], { weekday: "long" }) : d.toLocaleDateString([], { month: "short", day: "numeric" });
  }
  var alerts = [], connected = false, open = false, busy = false, chipKey = "", sig = "";

  function paint() {
    var n = alerts.length;
    $("al-count").textContent = n ? n : "";
    $("al-count").style.color = n && alerts.some(function (a) { return a.level === "serious"; }) ? COL.serious : COL.warning;
    $("al-all").disabled = !n;
    if (!n) {
      $("al-list").innerHTML = '<div id="al-empty"><svg aria-hidden="true" width="34" height="34" viewBox="0 0 16 16" fill="none" stroke="var(--tx-5be38a)" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><circle cx="8" cy="8" r="6.5"></circle><path d="M5 8.2 L7.2 10.4 L11 6"></path></svg><b>All Clear</b><span>Nothing needs you right now.</span></div>';
      return;
    }
    $("al-list").innerHTML = alerts.map(function (a) {
      return '<article class="al-card" data-id="' + esc(a.id) + '"><span class="al-dot" style="background:' + (COL[a.level] || COL.warning) + '"></span>' +
        '<span class="al-t">' + esc(a.title) + '</span><span class="al-when">' + esc(when(a.since)) + '</span>' +
        '<span class="al-d">' + esc(a.detail) + (a.clears ? "<br>" + esc(a.clears) : "") + '</span>' +
        '<span class="al-code">Code ' + esc(a.id) + '</span>' +
        '<div class="al-b"><button type="button" data-act="clear" aria-label="Clear alert ' + esc(a.id) + '">Clear</button>' + (a.level === "serious" ? "" : '<button type="button" data-act="ignore" aria-label="Ignore alert ' + esc(a.id) + '">Ignore</button>') + '</div></article>';
    }).join("");
  }
  function chip() {
    var c = $("al-chip");
    if (!c) return;
    var n = alerts.length, key = connected + ":" + n;
    if (key === chipKey) return;
    chipKey = key;
    c.style.display = connected ? "inline-flex" : "none";
    c.disabled = !n;
    c.setAttribute("aria-label", n ? "Open Alerts, " + n : "All Clear, No Alerts");
    c.innerHTML = (n ? CROSS : CHECK) + (n ? (n > 1 ? n + " Alerts" : "1 Alert") : "All Clear");
  }
  function show() { if (open) return; open = true; paint(); $("al").setAttribute("aria-hidden", "false"); $("al").classList.add("on"); $("al-dim").classList.add("on"); }
  function hide() { if (!open) return; open = false; $("al").classList.remove("on"); $("al-dim").classList.remove("on"); $("al").setAttribute("aria-hidden", "true"); }
  function act(body) {
    if (busy) return;
    busy = true;
    fetch("/api/alerts", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) })
      .then(function (r) { return r.json(); }).then(function (d) { if (d && d.alerts) { alerts = d.alerts; paint(); chip(); } })
      .catch(function () {}).then(function () { busy = false; });
  }
  function poll() {
    fetch("/api/state", { cache: "no-store" }).then(function (r) { return r.json(); }).then(function (s) {
      connected = !!(s && s.connected);
      alerts = (s && s.alerts) || [];
      chip();
      var k = JSON.stringify(alerts);
      if (open && !busy && k !== sig) { sig = k; paint(); }
    }).catch(function () {});
  }
  function start() {
    var st = document.createElement("style"); st.textContent = CSS; document.head.appendChild(st);
    var box = document.createElement("div");
    box.innerHTML = '<div id="al-dim" aria-hidden="true"></div><section id="al" role="dialog" aria-modal="true" aria-labelledby="al-title" aria-hidden="true">' +
      '<div id="al-head"><h2 id="al-title">Alerts <span id="al-count"></span></h2>' +
      '<button type="button" id="al-x" aria-label="Close alerts"><svg aria-hidden="true" width="14" height="14" viewBox="0 0 14 14" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round"><path d="M2.5 2.5 L11.5 11.5 M11.5 2.5 L2.5 11.5"/></svg></button></div>' +
      '<div id="al-list"></div><div id="al-foot"><button type="button" id="al-all">Clear All</button><button type="button" id="al-done">Done</button></div></section>';
    while (box.firstChild) document.body.appendChild(box.firstChild);
    // The chip sits just left of the printer's state, top right of the printer card.
    var state = $("pstate");
    if (state && state.parentNode) {
      var c = document.createElement("button");
      c.type = "button"; c.id = "al-chip";
      state.parentNode.insertBefore(c, state);
      state.parentNode.style.alignItems = "center";
      c.addEventListener("click", function () { if (!c.disabled) show(); });
    }
    $("al-dim").addEventListener("click", hide); $("al-x").addEventListener("click", hide); $("al-done").addEventListener("click", hide);
    $("al-all").addEventListener("click", function () { act({ action: "clear_all" }); });
    $("al-list").addEventListener("click", function (e) { var b = e.target.closest("button[data-act]"); if (!b) return; act({ action: b.getAttribute("data-act"), id: b.closest(".al-card").getAttribute("data-id") }); });
    document.addEventListener("keydown", function (e) { if (e.key === "Escape" && open) hide(); });
    window.P3DAction = (function (prev) { return function (name) { if (name === "alerts") show(); else if (typeof prev === "function") prev(name); }; })(window.P3DAction);
    poll(); setInterval(poll, 2000);
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start); else start();
})();
