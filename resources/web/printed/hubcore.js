/* PRINT3D hub core.
 *
 * The part of the PRINT3D hub that turns a printer's own status reports into the data the
 * PRINT3D screens show, and turns button presses into printer commands. It is plain
 * JavaScript with no page or network code, so the same file runs inside the phone app and
 * in a test harness.
 *
 * The host supplies four functions on globalThis.__p3dEnv:
 *   load(key)        -> saved text for key, or null
 *   save(key, text)  -> keep text under key
 *   publish(text)    -> send a JSON command to the printer
 *   now()            -> current time in seconds
 * and calls P3DHub.onMessage(text) for every report the printer sends,
 * P3DHub.setLink({...}) when the connection changes, and
 * P3DHub.handle(method, path, bodyText) for each /api request from a screen.
 */
(function (global, make) {
  make(global);
  // One more, for a printer that is not the one on screen (bridge.js): its own state, nothing shared.
  global.P3DHubFor = function (env, model) {
    var own = { __p3dEnv: env, P3D_MODELS: global.P3D_MODELS, P3DBridge: { info: function () { return { model: model }; } } };
    make(own);
    return own.P3DHub;
  };
})(typeof globalThis !== "undefined" ? globalThis : this, function (root) {
  "use strict";
  // What the filament unit on the printer is called in alerts: its own name once the printer has said which it is.
  var boxName = "AMS";
  // Whether the printer has two nozzles, each with its own external spool position.
  var twoNozzles = false;

  var env = root.__p3dEnv || {};
  var now = function () { return env.now ? env.now() : Date.now() / 1000; };

  // ---- saved data ---------------------------------------------------------
  function loadJSON(key, fallback) {
    try {
      var t = env.load ? env.load(key) : null;
      return t ? JSON.parse(t) : fallback;
    } catch (e) { return fallback; }
  }
  function saveJSON(key, value) {
    try { if (env.save) env.save(key, JSON.stringify(value)); } catch (e) {}
  }

  var raw = {};                                   // merged printer report
  var k2Mode = false, k2Me = "", k2ErrText = "", k2ErrKey = 0, k2ErrSlot = "", k2Back = 0, k2Tool = {}, k2Moon = false, k2Rtc = false;                 // k2Me: this computer's address on the K2's network                             // the printer is a Creality K2 (its reports say so)
  var meta = { connected: false, configured: false, last_msg: 0, error: "" };
  var settings = { price_per_kg: 18.0, farmloop: false, name: "My Printer", hide_ludicrous: false };
  var library = null;
  function saveLibrary() {
    var shared = {}, k;
    for (k in library) if (k !== "slots" && k !== "snap" && k !== "pending") shared[k] = library[k];
    saveJSON("slots", { slots: library.slots, snap: library.snap, pending: library.pending || null });   // what the print running now takes is this printer's too
    saveJSON("library", shared);
  }
  var stats = null;
  var statsRt = { t: 0, state: "", saved: 0 };

  function loadAll() {
    applySettings(loadJSON("settings", {}), false);
    library = loadJSON("library", {});
    // Which spool is in which slot belongs to one printer (its own "slots" record); the spools
    // themselves are shared by every printer.
    var mine = loadJSON("slots", null);
    library.slots = (mine && mine.slots) || {};
    library.snap = (mine && mine.snap) || {};
    library.pending = mine && "pending" in mine ? mine.pending : library.pending || null;
    if (!Array.isArray(library.items)) library.items = [];
    if (!library.slots || typeof library.slots !== "object") library.slots = {};
    if (!library.snap || typeof library.snap !== "object") library.snap = {};
    if (!Array.isArray(library.usage)) library.usage = [];
    if (typeof library.next !== "number") library.next = 1;
    stats = loadJSON("stats", {});
    if (typeof stats.since !== "number") stats.since = now();
    if (typeof stats.run !== "number") stats.run = 0;
    if (typeof stats.prints !== "number") stats.prints = 0;
    if (typeof stats.failed !== "number") stats.failed = 0;
    if (!Array.isArray(stats.history)) stats.history = [];
    // Filament used on this printer since printed started following it (the history keeps only 40 prints).
    if (typeof stats.grams !== "number") stats.grams = stats.history.reduce(function (g, h) { return g + (Number(h.grams) || 0); }, 0);
    alertStore = loadJSON("alerts", {});
    ["ignored", "cleared", "seen"].forEach(function (k) { if (!isDict(alertStore[k])) alertStore[k] = {}; });
  }

  function applySettings(d, save) {
    if (d && typeof d === "object") {
      if (typeof d.name === "string" && d.name.trim()) settings.name = d.name.trim().slice(0, 40);
      ["farmloop", "hide_ludicrous"].forEach(function (k) {
        if (typeof d[k] === "boolean") settings[k] = d[k];
      });
      var v = parseFloat(d.price_per_kg);
      if (!isNaN(v) && v >= 1 && v <= 500) settings.price_per_kg = Math.round(v * 100) / 100;
    }
    if (save !== false) saveJSON("settings", settings);
    return JSON.parse(JSON.stringify(settings));
  }

  // ---- small helpers (same rules as the Pi hub) ---------------------------
  function num(v, dflt) {
    if (dflt === undefined) dflt = null;
    if (v === null || v === undefined || v === "" || typeof v === "object") return dflt;
    if (typeof v === "boolean") return v ? 1 : 0;
    var n = Number(v);
    return isNaN(n) ? dflt : n;
  }
  function toInt(v, dflt) {
    if (typeof v === "number") return Math.trunc(v);
    if (typeof v === "string" && /^\s*[-+]?\d+\s*$/.test(v)) return parseInt(v, 10);
    if (typeof v === "boolean") return v ? 1 : 0;
    if (dflt !== undefined) return dflt;
    throw new Error("not a whole number");
  }
  function fanPct(v) {
    var n = num(v);
    if (n === null) return null;
    return n <= 15 ? Math.round(n / 15.0 * 100) : Math.trunc(n);
  }
  function hexcolor(c) {
    c = String(c || "").trim();
    return c.length >= 6 ? "#" + c.slice(0, 6) : null;
  }
  function hex4(n) { return ("0000" + (n & 0xFFFF).toString(16).toUpperCase()).slice(-4); }
  function isDict(v) { return v !== null && typeof v === "object" && !Array.isArray(v); }
  function merge(dst, src) {
    Object.keys(src).forEach(function (k) {
      var v = src[k];
      if (isDict(v) && isDict(dst[k])) merge(dst[k], v); else dst[k] = v;
    });
  }
  function namePlates(name) {
    var m = /(\d+)\s*[-_ ]?plates?/i.exec(String(name || ""));
    return m ? parseInt(m[1], 10) : 0;
  }

  // ---- alerts -------------------------------------------------------------
  // Clear hides an alert until the printer stops reporting it (if it comes back, it shows again).
  // Ignore hides that alert for good, until it is taken off the ignored list. Nothing here is sent to the printer.
  var alertStore = { ignored: {}, cleared: {}, seen: {} };
  // Stop was pressed and the printer went on all the same. A K2 caught in its own loading or unloading routine does this: its
  // log of 2026-12-07 shows no stop arriving until it was switched off. Said on every printer, instead of nothing happening.
  var NO_STOP = "FFFF-0001";
  function alertCodes(p) {
    var codes = printerCodes(p), busy = ["RUNNING", "PAUSE", "PREPARE"].indexOf(p.gcode_state) >= 0;
    if (alertStore.stop && !busy && p.gcode_state) { alertStore.stop = 0; saveJSON("alerts", alertStore); }
    return alertStore.stop && now() - alertStore.stop > 30 ? [NO_STOP].concat(codes) : codes;
  }
  function printerCodes(p) {
    var list = (p.hms || []).filter(isDict).map(function (h) {
      var a = toInt(h.attr === undefined ? 0 : h.attr, 0), c = toInt(h.code === undefined ? 0 : h.code, 0);
      return hex4(Math.floor(a / 65536)) + "-" + hex4(a) + "-" + hex4(Math.floor(c / 65536)) + "-" + hex4(c);
    });
    var pe = toInt(p.print_error === undefined ? 0 : p.print_error, 0);
    if (pe) list.push(hex4(Math.floor(pe / 65536)) + "-" + hex4(pe));
    return list.filter(function (c, i) { return list.indexOf(c) === i && QUIET_CODES.indexOf(c) < 0 && !QUIET_CODE.test(c); });
  }
  // The printer's short codes (print_error): the code's third character says what kind it is.
  // 4: a print could not start or was ended. 8: it is paused, or waiting for somebody. C: a question or a note.
  // The ones the printer gives while it is fine (its own list has no words for them) are not alerts at all.
  var QUIET_CODES = ["0500-8030", "0300-8012", "0500-C011"];
  // An AMS slot's 0025 note: an X2D sends it each time a slot starts feeding and goes on printing (Ian, 2026-12-12: "the spool is fine").
  var QUIET_CODE = /^(07|12|18)[0-9A-F]{2}-2[0-3]00-0002-0025$/i;
  var STOP_CODES = ["0300-400C", "0500-400E"];
  function describeStop(code) {
    var w = code.split("-"), mod = w[0].slice(0, 2), unit = parseInt(w[0].slice(2), 16) || 0, kind = w[1].charAt(0);
    var busy = ["RUNNING", "PAUSE", "PREPARE"].indexOf((raw.print || {}).gcode_state) >= 0;
    var say = function (title, detail, clears, level) { return { title: title, detail: detail, clears: clears || "Clears when you resume the print.", level: level || "serious" }; };
    if (STOP_CODES.indexOf(code) >= 0) return say("Print Was Stopped", "The last print was cancelled.", "Clears when the next print starts.", "info");
    if (mod === "07" || mod === "12" || mod === "18") {
      var ext = unit === 0xFE || unit === 0xFF;
      var box = boxName;
      if (w[1] === "8011" || w[1] === "8015" || w[1] === "8030" || w[1] === "C030")
        return say("Filament Ran Out", (ext ? "The external spool" : "The slot the print is using in the " + box) + " is empty. Load filament, then resume the print.", "Clears when you load filament.");
      if (ext && (kind === "C" || w[1] === "8006" || w[1] === "8007" || w[1] === "8003"))
        return say("The Printer Is Waiting For You", "It is loading or unloading filament and has a question. Answer it on the Printer page or on the printer's screen.", "Clears when you answer it.", "warning");
      if (w[1] === "8010") return say("Spool Is Tangled Or Stuck", "The filament is hard to pull. Look for a tangle on the spool, then resume the print.");
      if (w[1] === "8007" || w[1] === "8016" || w[1] === "8013") return say("Filament Is Not Coming Out", "Look for a tangle on the spool or a clogged nozzle, then resume the print.");
      if (w[1] === "C008") return say("The " + box + " came unplugged", "Check its cable. The print carries on when it is back.", "Clears when it is connected.");
      if (kind === "8") return say("Filament Change Problem", "The printer could not load or unload filament. Look for a tangle or a stuck piece; the printer's screen says more.", "Check the printer screen to clear it.");
    }
    var known = {
      "0300-8001": ["Print Is Paused", "Somebody paused it. Resume when you are ready.", "info"],
      "0300-8013": ["Print Is Paused", "The print file asked for a pause here. Resume when you are ready.", "warning"],
      "0300-8003": ["The Print May Have Failed", "The camera thinks the print has turned to spaghetti. Look at Live View, then resume or stop it."],
      "0500-8099": ["The Print May Have Moved", "The camera thinks the print has shifted or fallen over. Look at Live View, then resume or stop it."],
      "0300-8005": ["Print Head Cover Came Off", "Put the front cover back on, check the print, then resume it."],
      "0300-8007": ["The Power Went Out", "The printer lost power during a print. If the print is still stuck to the plate, you can resume it."],
      "0300-800F": ["Front Door Is Open", "The print paused because the door is open. Close it, then resume the print."],
      "0300-8042": ["Front Door Is Open", "The print paused because the door is open. Close it, then resume the print."],
      "0300-8016": ["Nozzle Is Clogged", "Stop the print and clean the nozzle, or resume if it looks fine."],
      "0300-8014": ["Check The Nozzle And The Plate", "There is filament on the nozzle, or the plate is not seated. Stop the print and clean it, or resume if it looks fine."],
      "0300-8017": ["Something Is On The Plate", "The camera sees something on the plate. Clear it, then resume the print."],
      "0500-806E": ["Something Is On The Plate", "The camera sees something on the plate. Clear it, then resume the print."],
      "0300-8019": ["No Plate On The Bed", "The printer cannot find the build plate. Put it on straight, then resume the print."],
      "0500-8061": ["No Plate On The Bed", "The printer cannot find the build plate. Put it on straight, then resume the print."],
      "0500-8051": ["A Different Plate Is On The Bed", "The plate does not match the one the print was made for. Change the plate, or slice it again for this one."],
      "0300-800D": ["Filament Is Not Coming Out", "Look for a tangle on the spool or a clogged nozzle, then resume the print."],
      "0300-801A": ["Filament Is Not Coming Out", "Look for a tangle on the spool or a clogged nozzle, then resume the print."],
      "0300-800E": ["The Print File Is Missing", "The printer cannot read the file. Check its USB drive or memory card."],
      "0500-8013": ["The Print File Is Missing", "The printer cannot read the file. Check its USB drive or memory card."]
    }[code];
    if (known) return say(known[0], known[1], "", known[2]);
    if (kind === "C") return say("The Printer Has A Note For You", "Its screen says what it needs.", "Clears when the printer clears it.", "warning");
    if (kind === "8" && busy) return say("The Printer Needs You", "It is waiting for somebody to look at it. Its screen says why.", "Check the printer screen to clear it.");
    if (kind === "4" || (raw.print || {}).gcode_state === "FAILED") return say("Print Stopped With An Error", "The printer could not start or finish the print. Its screen says why.", "Check the printer screen to clear it.");
    return say("The Printer Needs A Look", "Its screen says what is wrong.", "Check the printer screen to clear it.", "warning");
  }
  // Plain words for a code. Exact wording only where the code's meaning is known; otherwise the part of the printer it came from.
  function describeAlert(code) {
    if (code === NO_STOP) return { title: "The Printer Did Not Stop", detail: "You pressed Stop, but the printer is still going. It may be caught loading or unloading filament. Stop it on the printer's own screen. If that does nothing either, switch it off and on.", clears: "Clears when the printer stops.", level: "serious" };
    var w = code.split("-"), mod = w[0].slice(0, 2), unit = parseInt(w[0].slice(2), 16) || 0;
    var sev = w.length === 4 ? parseInt(w[2], 16) : 2;          // Bambu: 1 fatal, 2 pauses the print until cleared, 3 info
    var level = sev <= 2 ? "serious" : sev === 3 ? "warning" : "info";
    var box = "ABCD".charAt(unit) || "", slot = 0;
    if (w.length === 4 && /^2[0-3]00$/.test(w[1])) slot = parseInt(w[1].charAt(1), 10) + 1;
    var where = mod === "07" ? (slot ? "Slot " + box + slot : boxName + " " + box) : (slot ? "Slot " + slot : "The " + boxName);
    // FE and FF are the external spool positions, not slots of a filament unit.
    if (mod === "07" && (unit === 0xFE || unit === 0xFF)) where = "The " + (twoNozzles ? (unit === 0xFE ? "left " : "right ") : "") + "external spool";
    if (mod === "C2") {
      var n = parseInt(w[2] + w[3], 16);
      // Known by the K2's own key (its console says what each means); the slot comes with it.
      if (k2ErrKey === 849) return { title: "Filament Did Not Unload", detail: "The filament" + (k2ErrSlot ? " in " + k2ErrSlot : "") + " did not pull back into the CFS. Find where it is caught, pull it out by hand, then follow the printer's screen.", clears: "Clears when the printer clears it.", level: "serious" };
      return { title: "The Printer Reported A Problem", detail: (k2ErrText ? k2ErrText + " " : "") + "Error " + n + ". Check the printer's screen.", clears: "Clears when the printer clears it.", level: "serious" };
    }
    if (w.length === 2) return describeStop(code);
    if ((mod === "07" || mod === "12") && slot && w[3] === "0001")
      return { title: "Filament Ran Out", detail: where + " is empty.", clears: "Clears when you load filament.", level: level };
    // printed's own plain wording, by the part of the printer a code names (its second block).
    // Each entry: what happened, then what to do. Codes not listed fall through to the general lines.
    if (w.length === 4) {
      var part = w[1], n2 = parseInt(part, 16);
      var say = function (title, detail, clears) { return { title: title, detail: detail, clears: clears || "Check the printer screen to clear it.", level: level }; };
      if (mod === "03") {
        if (part === "9600") return say("Front Door Is Open", "The printer noticed its door open. Close it; if the print paused, resume it.", "Clears when the door is closed.");
        if (part === "9700") return say("Top Cover Is Open", "The printer noticed its top cover open. Put it back; if the print paused, resume it.", "Clears when the cover is back.");
        if (part === "9800" || part === "9900") return say("Side Window Is Open", "A side window looks open. Close it; if the print paused, resume it.", "Clears when it is closed.");
        if (part === "0100" || part === "A400") return say("Bed Heating Problem", "The bed is not reaching or holding its temperature. Let it cool, then try again; if it repeats the bed heater or its sensor needs a look.");
        if (part === "0200" || part === "1E00" || (n2 >= 0xB000 && n2 <= 0xB600)) return say("Nozzle Heating Problem", "A nozzle is not reaching or holding its temperature. Check the nozzle is seated and its cables are plugged in.");
        if (part === "0900") return say("Filament Is Not Feeding", "The print head is struggling to push filament. Look for a tangle on the spool, a clogged nozzle, or filament stuck in the head.");
        if (part === "0D00" || part === "2D00" || part === "4A00" || part === "2000") return say("Bed Or Homing Check Failed", "The printer could not find the bed or level it. Seat the build plate properly and clear anything on or under the bed, then try again.");
        if (part === "2C00") return say("Something Is Under The Bed", "The printer felt an obstacle under the bed. Remove it before printing.");
        if (part === "0A00" || part === "0B00" || part === "0C00" || part === "1B00") return say("Bed Sensor Problem", "A bed sensor is reading wrong. Clear any stray filament around the bed, then restart the printer.");
        if (["0300", "0400", "1700", "3100", "3200", "3300", "3500", "3600", "3900", "3A00", "3C00", "3D00", "3E00"].indexOf(part) >= 0) return say("A Fan Is Slow Or Stopped", "One of the printer's fans is not spinning as it should. Look for stray filament in it and check its plug.");
        if (part === "0600" || part === "0700" || part === "0800" || part === "E500") return say("Movement Problem", "A motor is not moving as it should. Check nothing is blocking the print head or the bed, then restart the printer.");
        if (part === "1000" || part === "1100") return say("A Belt May Be Loose", "The printer's vibration check came back low. The belts may need tightening.");
        if (part === "1200") return say("Print Head Cover Came Off", "The front cover of the print head is off. Put it back on.");
        if (n2 >= 0x9000 && n2 <= 0x9400) return say("Chamber Heating Problem", "The chamber is not heating as expected. Close the door and top cover; if it repeats the chamber heater needs a look.");
        if (part === "A100" || part === "A700" || part === "AD00" || (n2 >= 0xAB00 && n2 <= 0xAB09)) return say("It Is Too Hot Inside", "The inside of the printer is hot, which can clog the nozzle with PLA. Open the door or top cover to let heat out.");
        if (n2 >= 0x4100 && n2 <= 0x4200) return say("Power Problem", "The printer reported a power fault. Turn it off, check the cables, and turn it back on.");
      }
      if (mod === "07" || mod === "12") {
        var last = w[3];
        if (slot && w[2] === "0001" && /^008[1-6]$/.test(last)) return say("Spool Tag Could Not Be Read", where + ": the printer could not read the spool's tag. Fine for spools without one; set the filament type by hand.", "Clears when the spool is changed or set by hand.");
        if (slot && (last === "0002")) return say("Slot Is Empty", where + " has no filament. Load a spool.", "Clears when you load filament.");
        if (slot && (last === "0003" || last === "0004")) return say("Filament May Have Snapped", where + ": the filament looks broken on its way to the print head. Pull it out and reload it.");
        if (slot && last === "0005") return say("Filament Ran Out", where + " is empty and the old filament did not clear cleanly. Check the print head for a stuck piece, then load a new spool.", "Clears when you load filament.");
        if (n2 >= 0x6000 && n2 <= 0x6300) return say("Spool Is Tangled Or Stuck", (slot ? where : "A slot in " + where.replace(/^The /, "the ")) + ": the filament is hard to pull. Look for a tangle on the spool.");
        if ((n2 >= 0x1000 && n2 <= 0x1300) || part === "0100") return say("Filament Is Slipping", "The " + boxName + " cannot grip the filament. Check the spool turns freely and the filament end is not chewed up.");
        if (part === "5000") return say(boxName + " Is Not Answering", "The printer lost contact with the " + boxName + ". Check its cable.");
        if (part === "5500") return say("Filament Tube Is Connected Wrong", "The tube between the print head and the filament buffer is in the wrong place. Reconnect it.");
        if (part === "5600") return say(boxName + " Is Cooling After Drying", "Wait for it to cool before loading or unloading.", "Clears by itself.");
      }
      if (mod === "0C") {
        if (part === "0300" && w[2] === "0003" && w[3] === "0008") return say("The Print May Have Failed", "The camera thinks the print has turned to spaghetti. Look at Live View and stop the print if it has.", "Clears when the print ends or you resume.");
        if (part === "0300") return say("First Layer Check Problem", "The printer could not check the first layer properly. Have a look at it yourself.");
        if (part === "0100" || part === "0200") return say("Print Head Scanner Problem", "The scanner on the print head is not working. Printing continues without its checks.");
        if (part === "0400") return say("Camera Problem", "The printer's overhead camera is not working. Restart the printer.");
      }
      if (mod === "05" && part === "0100") {
        if (w[3] === "0002") return say("Live View Camera Is Not Connected", "The printer cannot reach its own camera. Restart it; if it repeats the camera cable needs a look.");
        if (w[2] === "0003") return say("Recording Storage Problem", "The printer cannot record video or timelapses: its memory card is missing, full or read-only. Printing is not affected.");
      }
      if (mod === "05" && part === "0200") return { title: "Printer has no internet", detail: "The printer could not reach the internet. That is normal in LAN Only mode and does not affect printed.", clears: "Nothing to do.", level: "info" };
    }

    // The system group (05) says which part it is in its second block.
    if (mod === "05" && w.length === 4) {
      var sys = {
        "0100": ["Video Problem", "The printer's camera or its recording reported a problem."],
        "0200": ["Network Problem", "The printer reported a problem with its network connection."],
        "0300": ["Printer System Problem", "The printer's main system reported a problem."],
        "0400": ["Print File Problem", "The printer had trouble with the print file it was given."],
        "0500": ["Printer System Problem", "The printer's control board reported a problem."],
        "0600": ["Print Head Camera Problem", "The camera on the print head is not answering."]
      }[w[1]];
      if (sys) return { title: sys[0], detail: sys[1], clears: "The printer's screen says what to do. Clear it there.", level: level };
    }
    var t = {
      "03": ["Printer Reported A Problem", "Something with heating, fans or movement."],
      "05": ["Printer Reported A Problem", "Something with storage, Wi-Fi or the camera."],
      "07": [boxName + " Problem", where + " needs a look."],
      "12": [boxName + " Problem", where + " needs a look."],
      "18": ["Filament dryer problem", "The filament dryer reported a fault."],
      "08": ["Print head problem", "The print head reported a fault."],
      "0C": ["Camera spotted a problem", "The printer camera flagged the print."]
    }[mod] || ["Printer Reported A Problem", "Check the printer for details."];
    return { title: t[0], detail: t[1], clears: "Check the printer screen to clear it.", level: level };
  }
  function buildAlerts(p) {
    var codes = alertCodes(p), t = now(), changed = false;
    codes.forEach(function (c) { if (!alertStore.seen[c]) { alertStore.seen[c] = Math.round(t); changed = true; } });
    if (meta.connected && meta.last_msg && Array.isArray(p.hms)) {
      // Forget what the printer no longer reports, so a cleared alert shows again if it comes back.
      // (Only once the printer has actually sent its list: before that, "nothing reported" is not news.)
      ["cleared", "seen"].forEach(function (k) {
        Object.keys(alertStore[k]).forEach(function (c) { if (codes.indexOf(c) < 0) { delete alertStore[k][c]; changed = true; } });
      });
    }
    if (changed) saveJSON("alerts", alertStore);
    var order = { serious: 0, warning: 1, info: 2 };
    return codes.filter(function (c) { return !alertStore.ignored[c] && !alertStore.cleared[c]; }).map(function (c) {
      var d = describeAlert(c);
      return { id: c, title: d.title, detail: d.detail, clears: d.clears, level: d.level, since: alertStore.seen[c] || null };
    }).sort(function (a, b) { return (order[a.level] - order[b.level]) || ((b.since || 0) - (a.since || 0)); });
  }
  function alertAction(d) {
    var id = String(d.id || ""), act = d.action, codes = alertCodes(raw.print || {});
    if (act === "clear_all") codes.forEach(function (c) { if (!alertStore.ignored[c]) alertStore.cleared[c] = 1; });
    else if (!/^[0-9A-F]{4}(-[0-9A-F]{4}){1,3}$/.test(id)) return [400, { error: "bad alert" }];
    else if (act === "clear") alertStore.cleared[id] = 1;
    else if (act === "ignore") {
      if (describeAlert(id).level === "serious") return [400, { error: "Serious alerts can only be cleared" }];
      alertStore.ignored[id] = describeAlert(id).title;
    }
    else if (act === "unignore") delete alertStore.ignored[id];
    else return [400, { error: "bad action" }];
    saveJSON("alerts", alertStore);
    return [200, { ok: true, alerts: buildAlerts(raw.print || {}) }];
  }
  var STAGES = ["cooling", "peeling", "ejecting", "closing", "resetting"];
  var STAGE_SEED = { cooling: 1113, peeling: 194, ejecting: 42, closing: 50, resetting: 92 };

  // Bambu's preset codes, as the printer reports them for each slot
  var PRESETS = {
    GFL99: "Generic PLA", GFL96: "Generic PLA Silk", GFL95: "Generic PLA High Speed", GFL98: "Generic PLA-CF",
    GFA00: "Bambu PLA Basic", GFA01: "Bambu PLA Matte", GFA05: "Bambu PLA Silk", GFL03: "eSUN PLA+",
    GFL04: "Overture PLA", GFL00: "PolyLite PLA", GFG99: "Generic PETG", GFG96: "Generic PETG HF",
    GFG98: "Generic PETG-CF", GFB99: "Generic ABS", GFB98: "Generic ASA", GFU99: "Generic TPU",
    GFN99: "Generic PA", GFC99: "Generic PC", GFS99: "Generic PVA", GFS98: "Generic HIPS"
  };

  // ---- filament library ---------------------------------------------------
  function applyLibrary(out) {
    // A slot set by hand shows the library filament, until the printer reads something new there.
    var changed = false;
    var entries = (out.ams || []).map(function (a) { return [a.slot, a]; });
    if (out.ext) entries.push(["Ext", out.ext]);
    var byId = {};
    library.items.forEach(function (it) { byId[it.id] = it; });
    entries.forEach(function (pair) {
      var key = pair[0], a = pair[1];
      var read = [a.color === undefined ? null : a.color, a.type === undefined ? null : a.type];
      var idx = a.idx; delete a.idx;
      a.read = { color: read[0], type: read[1], preset: PRESETS[idx || ""] || null };
      var lid = library.slots[key];
      if (lid === undefined || lid === null) return;
      var it = byId[lid];
      var snap = library.snap[key];
      var snapSet = snap !== undefined && snap !== null;
      if (!it || (snapSet && JSON.stringify(snap) !== JSON.stringify(read))) {
        delete library.slots[key]; delete library.snap[key]; changed = true;
        return;
      }
      if (!snapSet) { library.snap[key] = read; changed = true; }
      a.color = it.color; a.type = it.material;
      a.lib = { id: it.id, name: it.name, brand: it.brand };
      if (it.grams !== null && it.grams !== undefined) {
        a.remain_g = it.grams;
        a.full_g = it.full === undefined ? 1000 : it.full;
      }
    });
    if (changed) saveLibrary();
  }

  function cleanItem(d) {
    function s(k, n) { return String(d[k] || "").trim().slice(0, n || 40); }
    function f(k, lo, hi, dflt) {
      var v = d[k];
      if (v === null || v === undefined || v === "" || typeof v === "object") return dflt;
      var n = Number(v);
      return isNaN(n) ? dflt : Math.max(lo, Math.min(hi, n));
    }
    var color = s("color", 7);
    if (!/^#[0-9a-fA-F]{6}$/.test(color)) color = "#808080";
    var full = Math.trunc(f("full", 100, 10000, 1000));
    var grams = (d.grams === null || d.grams === undefined || d.grams === "") ? null : Math.trunc(f("grams", 0, full, full));
    return {
      name: s("name") || "Unnamed", brand: s("brand"), material: s("material", 16) || "PLA", color: color.toUpperCase(),
      tmin: Math.trunc(f("tmin", 150, 350, 190)), tmax: Math.trunc(f("tmax", 150, 350, 230)),
      price: Math.round(f("price", 0, 500, 18) * 100) / 100, count: Math.trunc(f("count", 0, 999, 1)),
      full: full, grams: grams, used: Math.trunc(f("used", 0, 9999, 0))
    };
  }

  function libraryBody(extra) {
    var o = extra || {};
    o.items = library.items;
    o.slots = library.slots;
    o.usage = library.usage.slice(-8).reverse();
    return o;
  }

  function libraryAction(d) {
    var act = d.action, items = library.items, i;
    if (act === "add") {
      if (items.length >= 300) return [400, { error: "library is full" }];
      var it = cleanItem(d.item || {}); it.id = library.next; library.next += 1;
      items.push(it);
    } else if (act === "update") {
      for (i = 0; i < items.length; i++) {
        if (items[i].id === d.id) {
          var src = Object.assign({}, d.item || {});
          if (!("full" in src)) src.full = items[i].full === undefined ? 1000 : items[i].full;
          src.used = items[i].used || 0;
          if (!("grams" in src)) src.grams = items[i].grams;
          var nw = cleanItem(src); nw.id = items[i].id; items[i] = nw;
        }
      }
    } else if (act === "delete") {
      library.items = items.filter(function (x) { return x.id !== d.id; });
      var slots = {}, snap = {};
      Object.keys(library.slots).forEach(function (k) { if (library.slots[k] !== d.id) slots[k] = library.slots[k]; });
      Object.keys(library.snap).forEach(function (k) { if (k in slots) snap[k] = library.snap[k]; });
      library.slots = slots; library.snap = snap;
    } else if (act === "start" || act === "replace") {
      items.forEach(function (x) {
        if (x.id === d.id) {
          x.grams = x.full === undefined ? 1000 : x.full;
          if (act === "replace") {
            // one spool is finished and the next one of the same filament is on
            x.used = (x.used || 0) + 1;
            x.count = Math.max(1, (x.count === undefined ? 1 : x.count) - 1);
          }
        }
      });
    } else if (act === "assign") {
      var slot = String(d.slot || "").slice(0, 4);
      delete library.snap[slot];
      if (d.id === null || d.id === undefined) delete library.slots[slot];
      else if (slot && items.some(function (x) { return x.id === d.id; })) library.slots[slot] = d.id;
    } else if (act === "grams") {
      // How much is left on the spool in a slot, as weighed or told. Nothing else about it changes.
      var gs = String(d.slot || "").slice(0, 4), gv = Number(d.grams);
      var gi = items.filter(function (x) { return x.id === library.slots[gs]; })[0];
      if (!gi) return [404, { error: "no spool in the library is matched to slot " + gs }];
      if (!isFinite(gv) || gv < 0) return [400, { error: "grams must be a number, 0 or more" }];
      gi.grams = Math.round(Math.min(gv, Number(gi.full) || 10000));
    } else if (act === "usage") {
      // printed desktop: a print was just sent. Note which spool each filament prints from, how
      // much it will take, and what the spool held, so the end of the print can take it off.
      // Amounts are kept as "what was there before", so every open page lands on the same number.
      var uses = [], job = [];
      (Array.isArray(d.uses) ? d.uses : []).slice(0, 16).forEach(function (u) {
        var sl = String(u.slot || "").slice(0, 4), g = Number(u.grams);
        var id = library.slots[sl];
        var item = items.filter(function (x) { return x.id === id; })[0];
        // What it costs: the spool's own price, else the slicer's for that filament, else the price in Settings.
        var kg = item && item.price > 0 ? item.price * 1000 / (Number(item.full) || 1000) : Number(u.price) > 0 ? Number(u.price) : settings.price_per_kg;
        if (isFinite(g) && g > 0) job.push({ grams: g, cost: g / 1000 * kg, name: item ? item.name : "", spool: item && item.price > 0 ? item.price : 0 });
        if (item && isFinite(g) && g > 0) uses.push({ id: id, slot: sl, grams: g, base: (item.grams === null || item.grams === undefined) ? (Number(item.full) || 1000) : Number(item.grams), used: Number(item.used) || 0 });
      });
      library.pending = job.length ? { t: now(), uses: uses, job: job } : null;
    } else if (act === "skip") {
      library.pending = null;
    } else {
      return [400, { error: "unknown action" }];
    }
    saveLibrary();
    return [200, libraryBody({ ok: true })];
  }

  // ---- filament counted down when a print sent from printed ends ----------
  // A finished print takes all of it; a stopped or failed one takes the share that was printed.
  function gettingReady(st) { return st === "PREPARE" || st === "SLICING"; }
  function countFilament(result, p, unused) {
    var pend = library && library.pending;
    if (!pend || !Array.isArray(pend.uses)) return 0;
    var pct = Number(p.mc_percent);
    var share = result === "done" ? 1 : unused ? 0 : (isFinite(pct) ? Math.max(0, Math.min(100, pct)) / 100 : 0);
    var items = library.items || [], total = 0;
    pend.uses.forEach(function (u) {
      total += (u.grams || 0) * share;
      var item = items.filter(function (x) { return x.id === u.id; })[0];
      if (!item) return;
      var took = Math.round(u.grams * share * 10) / 10;
      item.grams = Math.max(0, Math.round((u.base - took) * 10) / 10);
      item.used = Math.round((u.used + took) * 10) / 10;
    });
    if (Array.isArray(pend.job)) { total = 0; pend.job.forEach(function (j) { total += j.grams * share; }); }   // a spool that is not in the library counts too
    library.pending = null;
    saveLibrary();
    return Math.round(total * 10) / 10;
  }

  // ---- hours and print history, counted while the app is connected --------
  function trackStats(p, t) {
    var st = p.gcode_state || "";
    if (!st) return;
    var name = p.subtask_name || p.gcode_file || "";
    var task = String(p.task_id || "");
    var lt = statsRt.t, ls = statsRt.state;
    if (ls === "RUNNING" && lt && t - lt < 120) stats.run += t - lt;
    var cur = stats.cur, event = false;
    if (st === "RUNNING" || st === "PAUSE" || st === "PREPARE") {
      if (!cur || cur.task !== task) {
        // ls === "" means the app connected after the job started, so the length is only what it saw
        cur = stats.cur = { task: task, name: name, start: t, partial: ls === "" };
        // The plate's picture from the send that started this print, if it was sent in the last 15 minutes.
        if (stats.next_thumb && t - stats.next_thumb.t < 900) { cur.thumb = stats.next_thumb.thumb; cur.sent = stats.next_thumb; }
        stats.next_thumb = null;
        event = true;
      } else if (name && !cur.name) cur.name = name;
      if (Number(p.total_layer_num) > 0) cur.layers = Number(p.total_layer_num);   // a K2 forgets it the moment it is done
    } else if (cur && (st === "FINISH" || st === "FAILED" || st === "STOPPED" || st === "IDLE") && ls === "" &&
               stats.history.some(function (h) { return samePrint(h, { name: cur.name || name, task: cur.task, end: t, seconds: t - cur.start }); })) {
      // Just opened, and the print it was following already ended and is in the history (another computer saw it end):
      // nothing to add (Ian, Dec 14).
      stats.cur = null;
      event = true;
    } else if (cur && (st === "FINISH" || st === "FAILED" || st === "STOPPED" || st === "IDLE")) {
      var result = st === "FINISH" ? "done" : (cur.stopped || st !== "FAILED") ? "stopped" : "failed";
      stats.history.push({ name: cur.name || name, end: t, seconds: Math.trunc(t - cur.start), result: result, layers: cur.layers || 0, task: cur.task, seen: ls !== "", partial: !!cur.partial, thumb: cur.thumb || "", file: (cur.sent && cur.sent.file) || "", project: (cur.sent && cur.sent.project) || "", plate: (cur.sent && cur.sent.plate) || 0 });
      stats.history = stats.history.slice(-40);
      stats.prints += 1;
      if (result !== "done") stats.failed += 1;
      stats.cur = null;
      event = true;
      // Stopped before it began printing: the percentage is still the last print's, and nothing was used.
      stats.history[stats.history.length - 1].grams = countFilament(result, p, gettingReady(ls) && t - lt < 120);
      stats.grams += Number(stats.history[stats.history.length - 1].grams) || 0;
    }
    statsRt.t = t; statsRt.state = st;
    if (event || t - statsRt.saved > 60) { saveJSON("stats", stats); statsRt.saved = t; }
  }

  // One print can be kept more than once: each computer (and the phone) that watched it end keeps its own entry, and one
  // that was off when it ended logs it when it comes back, stamped then (Ian, Dec 14: a print from Dec 13 showed twice
  // as "1:15 PM" and "1:16 PM"). A printer runs one print at a time, so two entries of the same name whose times
  // overlap (and whose job numbers agree, where both have one) are the same print: the first to see it end has the real end; the others fill in what it lacks (picture,
  // file, plate, grams). The kept list is left as it is, so the copies on other computers and phones agree.
  function startOf(h) { return (Number(h.end) || 0) - (Number(h.seconds) || 0); }
  function samePrint(a, b) {
    return a.name === b.name && (!a.task || !b.task || String(a.task) === String(b.task)) && startOf(a) <= (Number(b.end) || 0) && startOf(b) <= (Number(a.end) || 0);
  }
  function onePerPrint(list) {
    var out = [];
    (list || []).slice().sort(function (a, b) { return (Number(a.end) || 0) - (Number(b.end) || 0); }).forEach(function (h) {
      if (!h || !(Number(h.end) > 0)) { out.push(h); return; }
      var first = out.filter(function (o) { return o && samePrint(o, h); })[0];
      if (!first) { out.push(Object.assign({}, h)); return; }
      ["thumb", "file", "project", "plate", "grams", "layers"].forEach(function (k) { if (!first[k] && h[k]) first[k] = h[k]; });
      if (first.partial && !h.partial && Number(h.seconds) > 0) { first.seconds = h.seconds; first.partial = false; }
    });
    return out;
  }

  function lastResult() { var h = stats && stats.history; return h && h.length ? h[h.length - 1].result : ""; }


  // What the printer is doing right now (its "stg_cur" step), in plain words (Ian, Dec 6).
  // 0 is plain printing; 255 or -1 means no step. Codes match Bambu's own list (DeviceManager.cpp).
  var STEP_NAMES = {1:"Leveling The Bed",2:"Heating The Bed",3:"Vibration Test",4:"Changing Filament",5:"Waiting",6:"Out Of Filament",
    7:"Heating The Nozzle",8:"Calibrating Flow",9:"Scanning The Bed",10:"First Layer Check",11:"Plate Type Check",
    12:"Calibrating The Lidar",13:"Homing",14:"Cleaning The Nozzle",15:"Nozzle Heat Check",16:"Paused By You",
    17:"Front Cover Came Off",18:"Calibrating The Lidar",19:"Calibrating Flow",20:"Nozzle Heat Problem",21:"Bed Heat Problem",
    22:"Unloading Filament",23:"Motor Skipped Steps",24:"Loading Filament",25:"Motor Noise Tuning",26:"AMS Disconnected",
    27:"Hotend Fan Too Slow",28:"Chamber Heat Problem",29:"Cooling The Chamber",30:"Paused By Print File",31:"Motor Noise Test",
    32:"Filament On Nozzle",33:"Cutter Problem",34:"First Layer Problem",35:"Nozzle Clog",36:"Motion Accuracy Check",
    37:"Motion Tuning",38:"Motion Accuracy Check",39:"Nozzle Offset Check",40:"Leveling The Bed",
    41:"Release Lever Check",42:"Door And Cover Check",43:"Laser Calibration",44:"Plate Check",90:"Getting Ready",
    45:"Locating The Camera",46:"Calibrating The Camera",47:"Leveling The Bed",48:"Leveling The Bed",49:"Heating The Chamber",
    50:"Cooling The Bed",51:"Purging",52:"Filament Check",53:"Calibrating The Camera",54:"Waiting On Bed Heat"};
  function stepName(code, state) {
    if (state !== "RUNNING" && state !== "PAUSE" && state !== "PREPARE") return "";
    return STEP_NAMES[code] || "";
  }

  // ---- the report -> screen data translation ------------------------------
  function normalize() {
    var p = JSON.parse(JSON.stringify(raw.print || {}));
    var dev = p.device || {};
    // While a print is being got ready, some printers still report the last one's progress.
    if (gettingReady(p.gcode_state)) { p.mc_percent = 0; p.layer_num = 0; }
    var out = {
      configured: meta.configured, connected: meta.connected, error: meta.error,
      age: meta.last_msg ? now() - meta.last_msg : null,
      build: 1,
      // A Creality: its speeds have other names, and it may have to home before it can be moved (the axes, and what to say).
      creality: k2Mode, unhomed: k2Mode ? k2Unhomed() : "", unhomed_note: k2Mode && k2Unhomed() ? K2_HOME : "",
      // The printer says FAILED for a print somebody stopped (error 0300-400C or 0500-400E). That is not a failure.
      state: (p.gcode_state === "FAILED" && (Number(p.print_error) === 50348044 || Number(p.print_error) === 83902478 || lastResult() === "stopped")) ? "STOPPED" : (p.gcode_state || "UNKNOWN"),
      job: p.subtask_name || p.gcode_file || "",
      // What a Bambu printer with plate detection says about its build plate (device.plate: base, mat, cur_id, tar_id).
      plate_report: dev.plate && typeof dev.plate === "object" ? dev.plate : null,
      percent: num(p.mc_percent),
      remaining_min: num(p.mc_remaining_time),
      layer: num(p.layer_num),
      total_layers: num(p.total_layer_num),
      speed: num(p.spd_lvl),
      plate: num(p.plate_idx), plates: num(p.plate_cnt),
      wifi: p.wifi_signal === undefined ? null : p.wifi_signal,
      faults: [],
      print_error: num(p.print_error, 0),
      step: num(p.stg_cur, -1),
      fans: { part: fanPct(p.cooling_fan_speed), aux: fanPct(p.big_fan1_speed), chamber: fanPct(p.big_fan2_speed) },
      nozzles: [], bed: null, chamber: null, ams: [], ext: null, door: null
    };
    out.step_name = stepName(out.step, out.state);
    // door sensor: bit 23 of the "stat" status word on newer printers (home_flag on older ones)
    try {
      var word = null;
      if (p.stat !== undefined && p.stat !== null) word = parseInt(String(p.stat), 16);
      else if (p.home_flag !== undefined && p.home_flag !== null) word = toInt(p.home_flag);
      if (word !== null && !isNaN(word)) out.door = (Math.floor(word / 8388608) % 2) ? "open" : "closed";
    } catch (e) {}
    out.alerts = buildAlerts(p);
    out.faults = out.alerts.map(function (a) { return a.id; });
    out.task_id = String(p.task_id || "");

    // multi-plate jobs and whole-job timing (the eject stages need a FarmLoop kit and a hub)
    var medians = {}; STAGES.forEach(function (n) { medians[n] = STAGE_SEED[n]; });
    var overheadAll = STAGES.reduce(function (s, n) { return s + medians[n]; }, 0) / 60.0;
    var plates = Math.max(namePlates(out.job), Math.trunc(out.plates || 1));
    var plate = Math.trunc(out.plate || 1);
    out.phase = ""; out.stage_left_min = null; out.cool = null;
    out.job_percent = null; out.job_remaining_min = null;
    var isFarm = false;
    if (out.state === "RUNNING" || out.state === "PAUSE" || out.state === "PREPARE") {
      out.plates = plates; out.plate = Math.min(plate, plates);
      var prep = (out.percent || 0) <= 0 && !out.layer;
      out.phase = prep ? "preparing" : "printing";
      var curRem = out.remaining_min || 0.0;
      isFarm = plates > 1 || String(out.job).toUpperCase().indexOf("FL_") === 0;
      var stageRem = isFarm ? overheadAll : 0.0;
      if (isFarm) {
        var pc = out.percent || 0;
        var guess = pc < 97 ? (out.remaining_min || 0.0) / (1 - pc / 100.0) : (out.remaining_min || 0.0);
        var cur = Math.trunc(out.plate);
        var future = 0, i;
        for (i = cur + 1; i <= plates; i++) future += guess + overheadAll;
        var remaining = plate > plates ? 0.0 : curRem + stageRem + future;
        var total = guess * plates + overheadAll * plates;
        out.job_remaining_min = Math.round(remaining * 10) / 10;
        if (total > 0) out.job_percent = Math.round(Math.max(0.0, Math.min(100.0, 100.0 * (1 - remaining / total))) * 10) / 10;
      }
    }
    out.farm = isFarm;
    out.stage_min = {};
    STAGES.forEach(function (n) { out.stage_min[n] = Math.round(medians[n] / 60.0 * 10) / 10; });
    out.light = null;
    (p.lights_report || []).forEach(function (lr) {
      if (isDict(lr) && lr.node === "chamber_light") out.light = lr.mode === undefined ? null : lr.mode;
    });
    out.mapping = (p.mapping || []).filter(function (m) { return Number.isInteger(m) && m !== 65535; });
    out.price_per_kg = settings.price_per_kg;
    out.has_farmloop = !!settings.farmloop;
    // Never renamed: called after its model ("My X2D"), so two printers can be told apart (as PrintedHub does).
    var pinf = root.P3DBridge ? root.P3DBridge.info() : null, pmod = pinf && (root.P3D_MODELS || {})[pinf.model];
    out.printer_name = settings.name && settings.name !== "My printer" && settings.name !== "My Printer" ? settings.name : pmod ? "My " + pmod.name : "My Printer";
    out.hide_ludicrous = !!settings.hide_ludicrous;
    out.jobfile = null;
    // What the print running now will take and cost, when it was sent from PRINT3D (the phone's Home page shows it).
    var pj = library && library.pending && Array.isArray(library.pending.job) ? library.pending.job : null;
    out.use = null;
    if (pj && pj.length) {
      var ug = 0, uc = 0; pj.forEach(function (j) { ug += j.grams; uc += j.cost; });
      out.use = { grams: Math.round(ug * 10) / 10, cost: Math.round(uc * 100) / 100, name: pj.length === 1 ? pj[0].name : "", spool: pj.length === 1 ? pj[0].spool : 0, spools: pj.length };
    }

    // nozzles: newer dual-nozzle layout first, classic single-nozzle fields as fallback
    try {
      (((dev.extruder || {}).info) || []).forEach(function (e) {
        var t = toInt(e.temp === undefined ? 0 : e.temp);
        // on dual-nozzle printers the AMS-fed (main) nozzle reports as id 1 and the aux nozzle as id 0
        var star = e.star;
        out.nozzles.push({
          id: e.id === undefined ? null : e.id, role: e.id === 1 ? "Main" : "Aux",
          temp: t & 0xFFFF, target: t >> 16,
          // whether the printer feels filament in this nozzle's extruder (null when it does not say)
          has_filament: e.info === undefined ? null : ((toInt(e.info) >> 1) & 1) === 1,
          snow: (star !== null && star !== undefined && star !== 65535) ? star : (e.snow === undefined ? null : e.snow)
        });
      });
      // nozzle size fitted, where the printer says: per nozzle on newer printers, one figure on older ones
      (((dev.nozzle || {}).info) || []).forEach(function (z) {
        var d = Number(z.diameter);
        var hit = out.nozzles.filter(function (n) { return n.id === z.id; })[0];
        if (hit && isFinite(d) && d > 0) hit.size = d;
      });
      var main = out.nozzles.filter(function (n) { return n.role === "Main"; });
      var rest = out.nozzles.filter(function (n) { return n.role !== "Main"; });
      out.nozzles = main.concat(rest);
    } catch (e) {}
    if (!out.nozzles.length && p.nozzle_temper !== undefined && p.nozzle_temper !== null) {
      out.nozzles.push({ id: 0, temp: num(p.nozzle_temper), target: num(p.nozzle_target_temper) });
    }
    if (p.bed_temper !== undefined && p.bed_temper !== null) {
      out.bed = { temp: num(p.bed_temper), target: num(p.bed_target_temper) };
    } else {
      try {
        var bt = toInt(((dev.bed || {}).info || {}).temp);
        out.bed = { temp: bt & 0xFFFF, target: bt >> 16 };
      } catch (e) {}
    }
    if (p.chamber_temper !== undefined && p.chamber_temper !== null) {
      out.chamber = num(p.chamber_temper);
    } else {
      try { out.chamber = toInt(((dev.ctc || {}).info || {}).temp) & 0xFFFF; } catch (e) {}
    }
    // newer printers report exact fan percentages here; prefer them over the coarse 0-15 values
    try {
      (((dev.airduct || {}).parts) || []).forEach(function (part) {
        var key = { 0: "part", 5: "aux", 2: "chamber" }[part.func];
        if (key) out.fans[key] = toInt(part.state);
      });
    } catch (e) {}

    var ams = p.ams || {};
    var trayNow = String(ams.tray_now === undefined ? "" : ams.tray_now);
    (ams.ams || []).forEach(function (unit) {
      var u = toInt(unit.id === undefined ? 0 : unit.id, 0);
      (unit.tray || []).forEach(function (tray) {
        var t = toInt(tray.id === undefined ? 0 : tray.id, 0);
        if (!tray.tray_type && !unit.k2) return;
        var r = num(tray.remain);
        out.ams.push({
          slot: String.fromCharCode(65 + u) + (t + 1), type: tray.tray_type || "",
          // what to call it on screen: Bambu's A1 to A4; Creality's own 1A to 1D
          label: unit.k2 ? (u + 1) + String.fromCharCode(65 + t) : String.fromCharCode(65 + u) + (t + 1),
          color: hexcolor(tray.tray_color),
          remain: (r !== null && r >= 0) ? Math.trunc(r) : null,
          active: trayNow === String(u * 4 + t),
          tmin: num(tray.nozzle_temp_min), tmax: num(tray.nozzle_temp_max),
          idx: tray.tray_info_idx === undefined ? null : tray.tray_info_idx
        });
      });
      // kind: which filament unit it is, as the printer says (1 AMS, 2 AMS Lite, 3 AMS 2 Pro, 4 AMS HT)
      if (u === 0 && typeof unit.info === "string" && /^[0-9a-f]+$/i.test(unit.info)) boxName = ({ 1: "AMS", 2: "AMS Lite", 3: "AMS 2 Pro", 4: "AMS HT", 5: "CFS" })[parseInt(unit.info.slice(-1), 16) & 0xF] || "AMS";
      if (u === 0) out.ams_env = { humidity: num(unit.humidity_raw), temp: num(unit.temp), kind: (typeof unit.info === "string" && /^[0-9a-f]+$/i.test(unit.info)) ? (parseInt(unit.info.slice(-1), 16) & 0xF) : null };
    });
    // every external spool position the printer has: one, or one per nozzle (254 left, 255 right)
    out.exts = [];
    (Array.isArray(p.vir_slot) ? p.vir_slot : (isDict(p.vt_tray) ? [p.vt_tray] : [])).forEach(function (v) {
      if (!isDict(v)) return;
      out.exts.push({ unit: toInt(v.id === undefined ? 255 : v.id, 255), type: v.tray_type || "", color: v.tray_type ? hexcolor(v.tray_color) : null,
        tmin: num(v.nozzle_temp_min), tmax: num(v.nozzle_temp_max) });
    });
    twoNozzles = (((dev.extruder || {}).info) || []).length > 1;
    var vt = p.vt_tray;
    if (!vt && Array.isArray(p.vir_slot) && p.vir_slot.length) vt = p.vir_slot[0];
    if (isDict(vt) && vt.tray_type) {
      out.ext = {
        type: vt.tray_type, color: hexcolor(vt.tray_color),
        tmin: num(vt.nozzle_temp_min), tmax: num(vt.nozzle_temp_max),
        idx: vt.tray_info_idx === undefined ? null : vt.tray_info_idx,
        // the printer's own number for this spool position (254 or 255), for load and unload
        unit: toInt(vt.id === undefined ? 255 : vt.id, 255)
      };
    }
    try { applyLibrary(out); } catch (e) {}

    // which nozzle is active, and which spool feeds each one
    var activeId = null;
    try { activeId = (toInt((dev.extruder || {}).state) >> 4) & 0xF; } catch (e) { activeId = null; }
    var oneSize = Number(p.nozzle_diameter);
    if (isFinite(oneSize) && oneSize > 0) out.nozzles.forEach(function (n) { if (!n.size) n.size = oneSize; });
    out.nozzles.forEach(function (n) {
      n.active = (activeId !== null && out.nozzles.length > 1) ? (n.id === activeId) : !!n.target;
      n.feed = null;
      var sn = n.snow; delete n.snow;
      // A nozzle names a source even when nothing is in it (the last one chosen); where the
      // printer says it feels no filament there, nothing is loaded.
      if (Number.isInteger(sn) && sn !== 65535 && n.has_filament !== false) {
        var unit = sn >> 8, tray = sn & 0xFF;
        if (unit >= 254) {
          // 254 and 255 are the two external spool positions
          (p.vir_slot || []).forEach(function (v) {
            if (isDict(v) && String(v.id) === String(unit) && v.tray_type) {
              // each position has its own filament; the library name only for the one shown as "ext"
              var e = out.ext && out.ext.unit === unit ? out.ext : {};
              n.feed = { name: "Ext", unit: unit, type: v.tray_type, color: hexcolor(v.tray_color), label: (e.lib || {}).name || null };
            }
          });
        } else {
          var slot = String.fromCharCode(65 + unit) + (tray + 1);
          out.ams.forEach(function (a) {
            if (a.slot === slot) n.feed = { name: slot, shown: a.label, type: a.type, color: a.color, label: (a.lib || {}).name || null };
          });
        }
      } else if (out.nozzles.length === 1) {
        out.ams.forEach(function (a) {
          if (a.active) n.feed = { name: a.slot, shown: a.label, type: a.type, color: a.color, label: (a.lib || {}).name || null };
        });
      }
    });
    // Where the nozzles say what is in them, a slot is "in use" only if a nozzle holds its
    // filament (the printer keeps naming the last slot after it has been pulled back).
    if (out.nozzles.some(function (n) { return n.has_filament === true || n.has_filament === false; }))
      out.ams.forEach(function (a) { a.active = out.nozzles.some(function (n) { return n.feed && n.feed.name === a.slot; }); });
    // Finished, on every printer: 100%, nothing left, all the layers, and the time it was done (when PRINT3D saw it end).
    out.done_at = null;
    if (out.state === "FINISH") {
      var fin = stats.history[stats.history.length - 1] || {};
      if (fin.result !== "done" || !("task" in fin) || fin.task !== String(p.task_id || "") || fin.name !== (p.subtask_name || p.gcode_file || "")) fin = {};
      out.percent = 100; out.remaining_min = 0;
      out.total_layers = out.total_layers || fin.layers || null;
      out.layer = out.total_layers;
      if (fin.seen) out.done_at = fin.end;
    }
    out.stats = {
      since: stats.since, hours: Math.round((stats.run / 3600.0) * 10) / 10, lifetime: !!stats.manual,
      prints: stats.prints, failed: stats.failed, grams: Math.round(stats.grams || 0), history: onePerPrint(stats.history).slice(-4).reverse(), log: onePerPrint(stats.history).reverse()
    };
    return out;
  }

  // ---- what the phone's lock screen is told -------------------------------
  // One short line for a problem: what to do, in words that fit the card without wrapping.
  var SHORT = {
    "The Printer Did Not Stop": "Stop it on the printer's own screen.",
    "Spool Is Tangled Or Stuck": "Free the spool, then resume.", "Filament Is Not Coming Out": "Check the spool and the nozzle, then resume.",
    "Filament Is Not Feeding": "Check the spool and the nozzle.", "Filament Is Slipping": "Check that the spool turns freely.",
    "Filament May Have Snapped": "Pull it out and load it again.", "Filament Change Problem": "The printer could not change filament.",
    "Filament Did Not Unload": "Free it at the CFS, then see the printer.",
    "Slot Is Empty": "Load a spool to carry on.", "Front Door Is Open": "Close it, then resume the print.", "Top Cover Is Open": "Put it back, then resume the print.",
    "Side Window Is Open": "Close it, then resume the print.", "Print Head Cover Came Off": "Put it back on, then resume the print.",
    "The Print May Have Failed": "Look at the camera, then resume or stop it.", "The Print May Have Moved": "Look at the camera, then resume or stop it.",
    "The Power Went Out": "You can resume if it is still on the plate.", "Nozzle Is Clogged": "Clean it, or resume if it looks fine.",
    "Check The Nozzle And The Plate": "Clean them, or resume if it looks fine.", "Something Is On The Plate": "Clear it, then resume the print.",
    "Something Is Under The Bed": "Take it out before printing.", "No Plate On The Bed": "Put the plate on straight, then resume.",
    "A Different Plate Is On The Bed": "Change the plate, then resume.", "The Print File Is Missing": "Check the printer's USB drive or card.",
    "The Printer Is Waiting For You": "It has a question about the filament.", "The Printer Has A Note For You": "Its screen says what it needs.",
    "The Printer Needs You": "Its screen says why.", "The Printer Needs A Look": "Its screen says what is wrong.",
    "Print Stopped With An Error": "The printer's screen says why.", "The Printer Reported A Problem": "The printer's screen says what it is.",
    "Bed Or Homing Check Failed": "Seat the plate and clear the bed.", "It Is Too Hot Inside": "Open the door or the top cover.",
    "A Fan Is Slow Or Stopped": "One of the printer's fans needs a look.", "Nozzle Heating Problem": "The nozzle is not holding its heat.",
    "Bed Heating Problem": "The bed is not holding its heat.", "Movement Problem": "Check that nothing blocks the head or bed.",
    "First Layer Check Problem": "Have a look at it yourself."
  };
  function shortAlert(list) {
    if (!list.length) return null;
    var title = list[0].title, same = list.filter(function (a) { return a.title === title; }), msg = SHORT[title] || "Open PRINT3D to see what to do.";
    if (title === "Filament Ran Out") {
      var slot = null;
      same.forEach(function (a) { slot = slot || /^(Slot \w{1,3}|The (?:\w+ )?external spool) is empty/.exec(a.detail); });
      msg = slot ? slot[0] + ". Load it, then resume." : "Load filament, then resume the print.";
    }
    // again: worth saying every time, not once an hour. (Named by its words: the printer may give it two codes.)
    return { id: title, title: title, msg: msg, again: title === "Filament Ran Out" };
  }
  function card() {
    var s = normalize();
    if (!s.connected || s.age === null || s.age > 120) return { on: false };
    var name = String(s.job || "").replace(/\.gcode(\.3mf)?$|\.3mf$/i, "").trim() || "Your print";
    if (k2Mode) name = name.replace(/_+/g, " ").trim() || "Your print";      // sent to a Creality, a name loses its spaces
    var out = { on: true, key: s.task_id + "|" + name, mode: "idle", label: "", job: name, pct: Math.round(s.percent || 0), left: Math.round((s.remaining_min || 0) * 60),
      layer: s.layer || 0, layers: s.total_layers || 0, msg: "", took: 0, grams: 0, bed: s.bed && isFinite(s.bed.temp) ? s.bed.temp : 0, alert: null };
    var last = stats.history[stats.history.length - 1] || {};
    if (["RUNNING", "PAUSE", "PREPARE", "SLICING"].indexOf(s.state) >= 0) {
      out.alert = shortAlert(s.alerts.filter(function (a) { return a.level === "serious" || (s.state === "PAUSE" && a.level === "warning"); }));
      if (s.state === "PAUSE" && out.alert) { out.mode = "needs"; out.label = "Needs You"; out.job = out.alert.title; out.msg = out.alert.msg; }
      else if (s.state === "PAUSE") { out.mode = "paused"; out.label = "Paused"; }
      else if (s.phase === "printing") { out.mode = "printing"; out.label = s.step_name && s.step !== 0 ? s.step_name : "Printing Now"; }
      else { out.mode = "ready"; out.label = s.step_name || "Getting Ready"; out.msg = "Startup Sequence - Printing Will Begin Shortly"; }
      return out;
    }
    var ended = { FINISH: "done", STOPPED: "stopped", FAILED: "failed" }[s.state];
    if (!ended) ended = s.state === "IDLE" && last.end && now() - last.end < 600 ? last.result : "idle";
    out.mode = ended; out.left = 0;
    out.label = { done: "Print Complete", stopped: "Stopped", failed: "Print Failed" }[ended] || "";
    if (ended === "done") { out.pct = 100; out.took = last.partial ? 0 : Math.round(last.seconds || 0); out.grams = Math.round(last.grams || 0); }
    if (ended === "failed") { out.alert = shortAlert(s.alerts.filter(function (a) { return a.level === "serious"; })); if (out.alert) { out.job = out.alert.title; out.msg = out.alert.msg; } }
    return out;
  }

  // ---- commands -----------------------------------------------------------
  function publish(obj) {
    if (!env.publish) return false;
    env.publish(JSON.stringify(obj));
    return true;
  }
  function parseBody(text) {
    if (!text) return {};
    try { var d = JSON.parse(text); return isDict(d) ? d : {}; } catch (e) { return null; }
  }
  function reply(status, obj) { return { status: status, type: "application/json", body: JSON.stringify(obj) }; }

  function handle(method, path, bodyText) {
    path = String(path || "").split("?")[0];
    method = String(method || "GET").toUpperCase();
    if (method === "GET") {
      if (path === "/api/state") return reply(200, normalize());
      if (path === "/api/card") return reply(200, card());
      if (path === "/api/settings") {
        var s = JSON.parse(JSON.stringify(settings));
        s.printer_connected = !!meta.connected; s.configured = !!meta.configured;
        return reply(200, s);
      }
      if (path === "/api/library") return reply(200, libraryBody({ price_per_kg: settings.price_per_kg }));
      if (path === "/api/jobs") return reply(200, { jobs: [], price_per_kg: settings.price_per_kg });
      // The printer's last answer to a load or unload (the filament card reads it).
      if (path === "/api/filament") return reply(200, { reply: filReply, t: filReplyAt });
      if (path === "/api/alerts/ignored") return reply(200, { ignored: Object.keys(alertStore.ignored).map(function (c) {
        return { id: c, title: describeAlert(c).title };
      }) });
      return reply(404, { error: "not found" });
    }
    if (method !== "POST") return reply(405, { error: "not allowed" });
    var d = parseBody(bodyText);
    if (d === null) return reply(400, { error: "bad request" });
    if (path === "/api/settings") return reply(200, applySettings(d));
    if (path === "/api/library") { var r = libraryAction(d); return reply(r[0], r[1]); }
    if (path === "/api/stats") {
      // The printer's real totals, typed in by its owner (printed only counts what it sees);
      // counting carries on from these.
      var sh = Number(d.hours), sp = Number(d.prints);
      if (!isFinite(sh) || sh < 0 || sh > 200000 || !isFinite(sp) || sp < 0 || sp > 1000000) return reply(400, { error: "bad totals" });
      stats.run = sh * 3600; stats.prints = Math.round(sp); stats.manual = true;
      saveJSON("stats", stats);
      return reply(200, { ok: true });
    }
    if (path === "/api/history_thumb") {
      // printed desktop: a print was just sent; its plate picture, the sliced file kept for Print
      // Again and the project to open go on the history card of the print that starts next (or
      // the one already running, if the printer was quicker).
      var th = String(d.thumb || ""), fi = String(d.file || ""), pj = String(d.project || "");
      if ((th && !/^data:image\/(jpeg|png);base64,[A-Za-z0-9+\/=]+$/.test(th)) || th.length > 80000) return reply(400, { error: "bad picture" });
      if ((fi && !/\.gcode\.3mf$/i.test(fi)) || fi.length > 1024 || (pj && !/\.3mf$/i.test(pj)) || pj.length > 1024) return reply(400, { error: "bad file" });
      var pn = parseInt(d.plate, 10); pn = pn > 0 && pn < 1000 ? pn : 0;
      var sent = { thumb: th, file: fi, project: pj, plate: pn };
      if (stats.cur && !stats.cur.sent && now() - stats.cur.start < 900) { stats.cur.sent = sent; stats.cur.thumb = th; }
      else stats.next_thumb = { thumb: th, file: fi, project: pj, plate: pn, t: now() };
      saveJSON("stats", stats);
      return reply(200, { ok: true });
    }
    if (path === "/api/alerts") { var ra = alertAction(d); return reply(ra[0], ra[1]); }
    if (path === "/api/job") return reply(404, { error: "not found" });

    var state = (raw.print || {}).gcode_state || "";
    if (!meta.connected) return reply(503, { error: "printer not connected" });
    if (k2Mode) return k2Command(path, d, state, reply);
    if (path === "/api/control") {
      var act = d.action;
      var busy = ["RUNNING", "PAUSE", "PREPARE", "SLICING"].indexOf(state) >= 0;
      var ok = (act === "pause" && state === "RUNNING") || (act === "resume" && state === "PAUSE") || (act === "stop" && busy);
      if (!ok) return reply(409, { error: "the printer is " + (state.toLowerCase() || "not ready") + ", so it can't " + act });
      if (act === "stop" && stats.cur) stats.cur.stopped = true;
      alertStore.stop = act === "stop" ? now() : 0; saveJSON("alerts", alertStore);   // kept, so every open page knows
      publish({ print: { sequence_id: "0", command: act, param: "" } });
      return reply(200, { ok: true });
    }
    var working = ["RUNNING", "PAUSE", "PREPARE", "SLICING"].indexOf(state) >= 0;
    if (path === "/api/move") {
      // Jogging is only for an idle printer. The moves are relative, with the printer's own travel limits switched on.
      if (working) return reply(409, { error: "The printer is busy, so it can't be moved by hand right now" });
      if (d.home === true) {
        publish({ print: { sequence_id: "0", command: "gcode_line", param: "G28 \n" } });
        return reply(200, { ok: true });
      }
      var axis = String(d.axis || "").toUpperCase(), dist = Number(d.dist);
      if (["X", "Y", "Z"].indexOf(axis) < 0 || !isFinite(dist) || dist === 0 || Math.abs(dist) > 50) return reply(400, { error: "bad move" });
      var feed = axis === "Z" ? 900 : 3000;
      publish({ print: { sequence_id: "0", command: "gcode_line",
        param: "M211 S \nM211 X1 Y1 Z1\nM1002 push_ref_mode\nG91 \nG1 " + axis + dist.toFixed(1) + " F" + feed + "\nM1002 pop_ref_mode\nM211 R\n" } });
      return reply(200, { ok: true });
    }
    if (path === "/api/filament") {
      // Load, unload and the printer's mid-change questions, for the Printer page's filament card
      // (the phone's, at home or through the computer). Only these filament commands go through.
      if (working) return reply(409, { error: "Load and Unload are locked while it prints." });
      var fd = String(d["do"] || ""), fs = String(d.slot || "");
      var ftemp = function (v, dflt) { v = parseInt(v, 10); return isFinite(v) && v >= -1 && v <= 320 ? v : dflt; };
      if (fd === "load" || fd === "unload") {
        var fmsg = { command: "ams_change_filament", sequence_id: "0" }, fext = /^EXT(254|255)$/.exec(fs), fams = /^([A-D])([1-4])$/.exec(fs);
        if (fext) {
          var funit = parseInt(fext[1], 10); fmsg.ams_id = funit;
          if (fd === "load") { var fm = ftemp(d.temp, 220); fmsg.curr_temp = fm; fmsg.tar_temp = fm; fmsg.target = funit; fmsg.slot_id = 0; }
          else { fmsg.curr_temp = 210; fmsg.tar_temp = 210; fmsg.target = 255; fmsg.slot_id = 255; }
        } else if (fams) {
          var fbox = fams[1].charCodeAt(0) - 65, ftray = parseInt(fams[2], 10) - 1, fn = fbox * 4 + ftray; fmsg.ams_id = fbox;
          if (fd === "load") { fmsg.curr_temp = ftemp(d.from_temp, -1); fmsg.tar_temp = ftemp(d.temp, -1); fmsg.target = fn === 0 ? fbox : fn; fmsg.slot_id = ftray; }
          else { fmsg.curr_temp = 210; fmsg.tar_temp = 210; fmsg.target = 255; fmsg.slot_id = 255; }
        } else return reply(400, { error: "Which slot?" });
        filReply = null; filReplyAt = 0;
        publish({ print: fmsg });
        return reply(200, { ok: true });
      }
      if (fd === "answer") {
        var fp = String(d.param || "");
        if (["resume", "done", "abort"].indexOf(fp) < 0) return reply(400, { error: "bad answer" });
        publish({ print: { command: "ams_control", sequence_id: "0", param: fp } });
        return reply(200, { ok: true });
      }
      if (fd === "confirm") {
        // The yes the printer asked for before pushing an external spool's filament out: its own
        // answer handed back with the warning marked as read. Built from the answer kept here,
        // never from what the page sends.
        if (!filReply || Number(filReply.err_code) !== 0x0502C033 || filReply.err_index === undefined) return reply(409, { error: "The printer is not asking anything now." });
        var back = JSON.parse(JSON.stringify(filReply)), fidx = back.err_index;
        back.err_code = 0;
        if (!Array.isArray(back.err_ignored)) back.err_ignored = [];
        back.err_ignored.push(fidx);
        back.rm_idx = back.err_ignored.map(function (i) { return { idx: i, mode: 0 }; });
        back.sequence_id = "0";
        filReply = null;
        publish({ print: back });
        return reply(200, { ok: true });
      }
      return reply(400, { error: "bad request" });
    }
    if (path === "/api/print") {
      // Starts a sliced file that the app has just copied onto the printer's storage.
      if (working) return reply(409, { error: "The printer is already busy" });
      var remote = String(d.remote || ""), plate = parseInt(d.plate, 10) || 1;
      if (!/^[A-Za-z0-9_.-]{1,80}\.gcode\.3mf$/.test(remote)) return reply(400, { error: "bad file name" });
      // One entry per filament: an AMS slot (0 to 3), an external spool by the printer's own
      // number (254 left nozzle, 255 right), or -1 for a filament the print does not use.
      var map = Array.isArray(d.mapping) ? d.mapping.map(function (m) { m = parseInt(m, 10); return (m >= 0 && m <= 3) || m === 254 || m === 255 ? m : -1; }) : [];
      // One nozzle: its external spool needs no naming (the printer has nowhere else to print from).
      if (!twoNozzles) map = map.map(function (m) { return m > 3 ? -1 : m; });
      var useAms = d.use_ams !== false && map.some(function (m) { return m >= 0 && m <= 3; });
      var named = d.use_ams !== false && map.some(function (m) { return m >= 0; });
      publish({ print: {
        sequence_id: "0", command: "project_file", param: "Metadata/plate_" + plate + ".gcode",
        project_id: "0", profile_id: "0", task_id: "0", subtask_id: "0", subtask_name: String(d.name || remote.replace(/\.gcode\.3mf$/, "")).slice(0, 80),
        file: "", url: "ftp:///" + remote, md5: "", timelapse: false, bed_type: "auto", bed_levelling: true,
        flow_cali: false, vibration_cali: false, layer_inspect: false, use_ams: useAms, ams_mapping: named ? map.map(function (m) { return m <= 3 ? m : -1; }) : [],
        ams_mapping2: named ? map.map(function (m) { return m > 3 ? { ams_id: m, slot_id: 0 } : m >= 0 ? { ams_id: 0, slot_id: m } : { ams_id: 255, slot_id: 255 }; }) : [] } });
      return reply(200, { ok: true });
    }
    if (path === "/api/light") {
      publish({ system: { sequence_id: "0", command: "ledctrl", led_node: "chamber_light", led_mode: d.on ? "on" : "off",
        led_on_time: 500, led_off_time: 500, loop_times: 0, interval_time: 0 } });
      return reply(200, { ok: true });
    }
    if (path === "/api/speed") {
      var level = parseInt(d.level, 10);
      // Silent, Standard, Sport, Ludicrous
      if ([1, 2, 3, 4].indexOf(level) < 0) return reply(400, { error: "speed must be 1 to 4" });
      if (level === 4 && settings.hide_ludicrous) return reply(400, { error: "Ludicrous is switched off in Settings" });
      publish({ print: { sequence_id: "0", command: "print_speed", param: String(level) } });
      return reply(200, { ok: true });
    }
    return reply(404, { error: "not found" });
  }

  // ---- Creality K2 commands ----
  // The same requests as a Bambu printer's, sent as Klipper G-code ({k2: {gcode}}) that the app
  // runs through Moonraker. Only these few: nothing here can start a print.
  var K2_SPEED = { 1: "QMODE", 2: "QMODE_EXIT\nM220 S50", 3: "QMODE_EXIT\nM220 S100", 4: "QMODE_EXIT\nM220 S125" };
  // The K2 switches its motors off at the end of every print and then no longer knows where the bed is.
  // Homing brings the bed up to the nozzle, so a finished part has to come off first.
  var K2_HOME = "Clear the bed, then tap Home All.";
  function k2Unhomed() { var h = k2Tool.homed_axes; return typeof h !== "string" ? "" : ["x", "y", "z"].filter(function (a) { return h.toLowerCase().indexOf(a) < 0; }).join(""); }
  // Creality's own socket says the same in words: autohome "X:1 Y:1 Z:0", curPosition "X:130.00 Y:130.00 Z:5.00".
  function k2ToolFromSocket(ws) {
    var t = {}, a = /X:(\d).*Y:(\d).*Z:(\d)/.exec(String(ws.autohome || "")), p = /X:(-?[\d.]+).*Y:(-?[\d.]+).*Z:(-?[\d.]+)/.exec(String(ws.curPosition || ""));
    if (a) t.homed_axes = (a[1] === "1" ? "x" : "") + (a[2] === "1" ? "y" : "") + (a[3] === "1" ? "z" : "");
    if (p) t.position = [Number(p[1]), Number(p[2]), Number(p[3])];
    var i = root.P3DBridge ? root.P3DBridge.info() : null, m = i && (root.P3D_MODELS || {})[i.model];
    if (m && m.size) { t.axis_minimum = [0, 0, 0]; t.axis_maximum = m.size; }
    return t;
  }
  function k2Command(path, d, state, reply) {
    var gcode = function (g) { return publish({ k2: { gcode: g } }) ? reply(200, { ok: true }) : reply(503, { error: "printer not connected" }); };
    var set = function (o) { return publish({ k2: { set: o } }) ? reply(200, { ok: true }) : reply(503, { error: "printer not connected" }); };
    var busy = ["RUNNING", "PAUSE", "PREPARE"].indexOf(state) >= 0;
    if (path === "/api/control") {
      var act = d.action;
      var ok = (act === "pause" && state === "RUNNING") || (act === "resume" && state === "PAUSE") || (act === "stop" && busy);
      if (!ok) return reply(409, { error: "the printer is " + (state.toLowerCase() || "not ready") + ", so it can't " + act });
      if (act === "stop" && stats.cur) stats.cur.stopped = true;
      alertStore.stop = act === "stop" ? now() : 0; saveJSON("alerts", alertStore);   // kept, so every open page knows
      // Through Creality's own socket, as its app does, so the printer's screen agrees.
      return set(act === "pause" ? { pause: 1 } : act === "resume" ? { pause: 0 } : { stop: 1 });
    }
    // No Moonraker (most K1 and Ender-3 V3 printers): only what Creality's own socket takes.
    if (path === "/api/light" && !k2Moon) return set({ lightSw: d.on ? 1 : 0 });
    if (path === "/api/light") return gcode("SET_PIN PIN=LED VALUE=" + (d.on ? 1 : 0));
    if (path === "/api/speed") {
      var level = parseInt(d.level, 10);
      if (!K2_SPEED[level]) return reply(400, { error: "speed must be 1 to 4" });
      if (level === 4 && settings.hide_ludicrous) return reply(400, { error: "Ultrafast is switched off in Settings" });
      if (state !== "RUNNING" && state !== "PAUSE") return reply(409, { error: "This printer takes a speed only while it prints." });
      // Quiet mode is a switch of its own (it also caps the acceleration); the other three are a percentage.
      if (!k2Moon) { var q = set({ speedMode: level === 1 ? 1 : 0 }); return level === 1 ? q : set({ setFeedratePct: { 2: 50, 3: 100, 4: 125 }[level] }); }
      return gcode(K2_SPEED[level]);
    }
    if (path === "/api/move") {
      if (busy) return reply(409, { error: "The printer is busy, so it can't be moved by hand right now" });
      if (d.home === true) return k2Moon ? gcode("G28") : set({ autohome: "X Y Z" });
      var axis = String(d.axis || "").toUpperCase(), dist = Number(d.dist);
      if (["X", "Y", "Z"].indexOf(axis) < 0 || !isFinite(dist) || dist === 0 || Math.abs(dist) > 50) return reply(400, { error: "bad move" });
      // Klipper refuses a move before homing or past the printer's limits, and the K2 then shows an error on
      // its own screen. Catch both here and say so in the app instead.
      var i = "XYZ".indexOf(axis), homed = String(k2Tool.homed_axes || "").toLowerCase();
      if (typeof k2Tool.homed_axes === "string" && homed.indexOf(axis.toLowerCase()) < 0)
        return reply(409, { error: K2_HOME });
      var pos = (k2Tool.position || [])[i], lo = (k2Tool.axis_minimum || [])[i], hi = (k2Tool.axis_maximum || [])[i];
      if (isFinite(pos) && isFinite(lo) && isFinite(hi)) {
        var to = Math.max(lo, Math.min(hi, pos + dist));
        if (Math.abs(to - pos) < 0.05) return reply(409, { error: "It can't go any further that way." });
        dist = to - pos;
      }
      if (!k2Moon) return set({ setPosition: axis + dist.toFixed(1) + " F" + (axis === "Z" ? 600 : 3000) });   // by that much, not to there
      return gcode("G91\nG1 " + axis + dist.toFixed(1) + " F" + (axis === "Z" ? 900 : 3000) + "\nG90");
    }
    if (path === "/api/filament") {
      if (busy) return reply(409, { error: "Load and Unload are locked while it prints." });
      var fd = String(d["do"] || ""), fm = /^A([1-4])$/.exec(String(d.slot || ""));
      if (fd !== "load" && fd !== "unload") return reply(409, { error: "The printer handles that on its own screen." });
      if (!fm) return reply(400, { error: "Which slot?" });
      // boxId 1 is the CFS; materialId its slot, 0 to 3. The printer heats, cuts and purges by itself.
      return set({ feedInOrOut: { boxId: 1, materialId: parseInt(fm[1], 10) - 1, isFeed: fd === "load" ? 1 : 0 } });
    }
    if (path === "/api/print") {
      // Starts a sliced file the app has just copied onto the K2 (its gcodes folder), as Creality
      // Print does: which CFS slot feeds each filament (colorMatch), then the start (multiColorPrint).
      // No slot named: it prints from whatever the printer is set to (opGcodeFile).
      if (busy) return reply(409, { error: "The printer is already busy" });
      var remote = String(d.remote || "");
      if (!/^[A-Za-z0-9_.-]{1,80}\.gcode$/.test(remote)) return reply(400, { error: "bad file name" });
      var slots = ((raw.print || {}).ams || {}).ams || [], cfs = slots[0] && slots[0].tray || [];
      var list = [];
      (Array.isArray(d.mapping) ? d.mapping : []).forEach(function (m, i) {
        m = parseInt(m, 10);
        if (!(m >= 0 && m <= 3) || i > 15) return;
        var t = cfs.filter(function (x) { return String(x.id) === String(m); })[0] || {};
        var c = String(t.tray_color || "FFFFFFFF").slice(0, 6);
        list.push({ id: "T1" + String.fromCharCode(65 + i), type: t.tray_type || "PLA", color: "#" + c.toLowerCase(), boxId: 1, materialId: m });
      });
      return publish({ k2: { print: { gcode: "/mnt/UDISK/printer_data/gcodes/" + remote, list: list } } }) ? reply(200, { ok: true }) : reply(503, { error: "printer not connected" });
    }
    return reply(404, { error: "not found" });
  }

  // ---- host entry points --------------------------------------------------
  var filReply = null, filReplyAt = 0;   // the printer's last answer to ams_change_filament
  // ---- Creality K2: the app sends {k2: {moon, ws, boxs}} and it is read as a Bambu report ----
  // moon: Moonraker's printer objects (status, temperatures); ws: what Creality's own socket on
  // port 9999 pushes (used where Moonraker had nothing); boxs: its boxsInfo (the CFS spools).
  var K2_STATE = { standby: "IDLE", printing: "RUNNING", paused: "PAUSE", complete: "FINISH", error: "FAILED", cancelled: "STOPPED" };
  function k2Color(c) {               // "#0ffffff" -> "FFFFFFFF" (RRGGBBAA)
    var h = String(c || "").replace("#", ""); if (h.length === 7) h = h.slice(1);
    return /^[0-9a-f]{6}$/i.test(h) ? (h + "FF").toUpperCase() : "";
  }
  function k2Num(v) { var n = parseFloat(v); return isFinite(n) ? n : undefined; }
  function k2Report(k) {
    var mr = isDict(k.moon) ? k.moon : {}, ws = isDict(k.ws) ? k.ws : {};
    var ps = mr.print_stats || {}, info = ps.info || {}, ex = mr.extruder || {}, bed = mr.heater_bed || {};
    var ch = mr["temperature_sensor chamber_temp"] || {}, led = mr["output_pin LED"];
    var pick = function (a, b) { return a !== undefined && a !== null ? a : b; };
    var p = {
      command: "push_status",
      gcode_state: K2_STATE[ps.state] || "UNKNOWN",
      subtask_name: String(ps.filename || ws.printFileName || "").replace(/^.*\//, "").replace(/\.gcode$/i, ""),
      // The printer's own count first: it is what its screen shows (the slicer's, in display_status, ran 7 to 11 points ahead).
      mc_percent: Math.round(pick(k2Num(ws.printProgress), pick(isDict(mr.display_status) ? mr.display_status.progress * 100 : undefined, k2Num(ws.dProgress))) || 0),
      mc_remaining_time: ws.printLeftTime > 0 ? Math.round(ws.printLeftTime / 60) : 0,
      layer_num: pick(info.current_layer, k2Num(ws.layer)) || 0, total_layer_num: pick(info.total_layer, k2Num(ws.TotalLayer)) || 0,
      nozzle_temper: pick(ex.temperature, k2Num(ws.nozzleTemp)), nozzle_target_temper: pick(ex.target, k2Num(ws.targetNozzleTemp)),
      bed_temper: pick(bed.temperature, k2Num(ws.bedTemp0)), bed_target_temper: pick(bed.target, k2Num(ws.targetBedTemp0)),
      chamber_temper: pick(ch.temperature, k2Num(ws.boxTemp)),
      lights_report: [{ node: "chamber_light", mode: (led ? led.value : ws.lightSw) ? "on" : "off" }],
      ams: { ams: [], tray_now: "" }
    };
    // Errors: the K2 reports one at a time ({errcode, key, value}). Passed on as an alert in a block
    // of its own ("C2"), with its own words when it gives any.
    var er = isDict(ws.err) ? ws.err : {}, ec = toInt(er.errcode, 0);
    p.hms = ec ? [{ attr: 0xC2000000, code: ec }] : [];
    k2ErrText = ec && er.value ? String(er.value).slice(0, 160) : "";
    k2ErrKey = ec ? toInt(String(er.key === undefined ? "" : er.key).replace(/^key/, ""), 0) : 0;
    var sl = /(\d)\W+([A-D])\b/.exec(k2ErrText);          // [ 1, "C" ]: box 1, slot C
    k2ErrSlot = sl ? sl[1] + sl[2] : "";
    if (sl && k2ErrText.length < 16) k2ErrText = "Slot " + k2ErrSlot + ".";
    // Speed: Silent is the K2's quiet mode (the Qmode macro); otherwise it goes by the speed factor.
    var qm = mr["gcode_macro Qmode"], gm = mr.gcode_move;
    if (qm && Number(qm.flag) === 1) p.spd_lvl = 1;
    else if (gm && isFinite(gm.speed_factor)) p.spd_lvl = gm.speed_factor <= 0.75 ? 2 : gm.speed_factor <= 1.1 ? 3 : 4;
    // Fans, as percentages (hubcore takes anything over 15 as a percentage already; 1 to 15 would be read as Bambu's steps).
    var fpc = function (v) { v = k2Num(v); return v === undefined ? undefined : v > 0 && v <= 15 ? 16 : v; };
    p.cooling_fan_speed = fpc(ws.modelFanPct); p.big_fan1_speed = fpc(ws.auxiliaryFanPct); p.big_fan2_speed = fpc(ws.caseFanPct);
    // Without Moonraker, Creality's own state: 0 idle, 1 printing, 2 done, 4 stopped, 5 paused;
    // 6 pausing, 8 resuming (the nozzle heats up again, about a minute on a K2), 9 starting, 7 stopping (recorded from a K2).
    if (!ps.state && ws.state !== undefined) p.gcode_state = { 0: "IDLE", 1: "RUNNING", 2: "FINISH", 4: "STOPPED", 5: "PAUSE", 6: "PAUSE", 7: "RUNNING", 8: "RUNNING", 9: "RUNNING" }[Number(ws.state)] || "UNKNOWN";
    var fr = k2Num(ws.curFeedratePct);
    if (p.spd_lvl === undefined && fr > 0) p.spd_lvl = Number(ws.speedMode) === 1 ? 1 : fr <= 75 ? 2 : fr <= 110 ? 3 : 4;
    // Before the file itself starts (heating, levelling, the purge line) Klipper still says
    // "standby" or "complete" from the last job; Creality's own state 1 says it is printing.
    if (Number(ws.state) === 1 && (p.gcode_state === "IDLE" || p.gcode_state === "FINISH" || p.gcode_state === "UNKNOWN")) {
      p.gcode_state = "RUNNING";
      // Its progress is still the last print's (100%): the new one has none yet.
      p.mc_percent = 0; p.layer_num = 0; p.mc_remaining_time = 0;
      // And Klipper still names the last print.
      if (ws.printFileName || !p.subtask_name) p.subtask_name = String(ws.printFileName || "").replace(/^.*\//, "").replace(/\.gcode$/i, "");
    }
    // Resume was pressed and the nozzle is heating up again (about a minute): Klipper still says "paused".
    if (Number(ws.state) === 8 && (p.gcode_state === "PAUSE" || p.gcode_state === "RUNNING")) {
      // Not for ever: after two minutes it is not heating up, it is stuck and waiting for somebody.
      if (!k2Back) k2Back = now();
      if (p.gcode_state === "RUNNING" || now() - k2Back < 120) { p.gcode_state = "RUNNING"; p.stg_cur = 7; }
    } else k2Back = 0;
    // What it is doing before the first layer: the K2 says no step, so it is read from the heaters
    // and the CFS (Bambu's step numbers, so the same names show). From layer 1 on, just printing.
    if (p.gcode_state === "RUNNING" && !(p.layer_num >= 1)) {
      var nT = k2Num(p.nozzle_temper), nG = k2Num(p.nozzle_target_temper), bT = k2Num(p.bed_temper), bG = k2Num(p.bed_target_temper);
      if (k2Num(ws.feedState) > 0) p.stg_cur = 24;                                  // loading filament from the CFS
      else if (bG > 0 && bT < bG - 3) p.stg_cur = 2;                                // heating the bed
      else if (nG > 0 && nT < nG - 5) p.stg_cur = 7;                                // heating the nozzle
      else if (nG > 0 && nG < 175) p.stg_cur = 90;                                  // wiping, homing and levelling run with a warm nozzle
      else if (nG >= 175) p.stg_cur = 51;                                           // hot and not printing yet: the purge line
    }
    var boxes = (isDict(k.boxs) && Array.isArray(k.boxs.materialBoxs)) ? k.boxs.materialBoxs : [];
    boxes.forEach(function (b) {
      if (b.id === 0) {                  // the external spool holder
        var e = (b.materials || [])[0];
        if (e) p.vt_tray = { id: "254", tray_type: e.type || "", tray_color: k2Color(e.color), nozzle_temp_min: e.minTemp, nozzle_temp_max: e.maxTemp };
        return;
      }
      // info "5": a CFS (the last digit says which kind of box; 1 to 4 are Bambu's). k2: its empty slots are shown too.
      var unit = { id: String(b.id - 1), temp: String(b.temp != null ? b.temp : ""), humidity_raw: String(b.humidity != null ? b.humidity : ""), info: "5", k2: true, tray: [] };
      (b.materials || []).forEach(function (m) {
        if (!m.state || !m.type) { unit.tray.push({ id: String(m.id) }); return; }   // empty or not set up
        unit.tray.push({ id: String(m.id), tray_type: m.type, tray_color: k2Color(m.color), tray_sub_brands: m.name,
          nozzle_temp_min: m.minTemp, nozzle_temp_max: m.maxTemp, remain: -1 });   // the K2 only guesses how much is left
        if (m.selected) p.ams.tray_now = String((b.id - 1) * 4 + m.id);
      });
      p.ams.ams.push(unit);
    });
    return { print: p };
  }

  function onMessage(text) {
    var data;
    try { data = JSON.parse(text); } catch (e) { return; }
    if (!isDict(data)) return;
    // A K2 sends its whole state every time: it replaces the last one, so a spool taken out is gone.
    if (isDict(data.k2)) { if (typeof data.k2.me === "string") k2Me = data.k2.me; k2Tool = isDict(data.k2.moon) && isDict(data.k2.moon.toolhead) ? data.k2.moon.toolhead : {}; k2Moon = isDict(data.k2.moon) && Object.keys(data.k2.moon).length > 0; if (!k2Moon && isDict(data.k2.ws)) k2Tool = k2ToolFromSocket(data.k2.ws); k2Rtc = isDict(data.k2.ws) && Number(data.k2.ws.webrtcSupport) === 1; data = k2Report(data.k2); raw = {}; k2Mode = true; }
    merge(raw, data);
    if (isDict(data.print) && data.print.command === "ams_change_filament" && data.print.result !== undefined) { filReply = data.print; filReplyAt = now(); }
    meta.last_msg = now();
    try { trackStats(raw.print || {}, meta.last_msg); } catch (e) {}
  }
  function setLink(m) {
    if (!m) return;
    ["connected", "configured"].forEach(function (k) { if (typeof m[k] === "boolean") meta[k] = m[k]; });
    if (typeof m.error === "string") meta.error = m.error;
    if (m.reset) { raw = {}; meta.last_msg = 0; k2Mode = k2Moon = k2Rtc = false; }
  }
  // Sent once when the connection opens: ask the printer for its full status.
  function hello() { return JSON.stringify({ pushing: { sequence_id: "0", command: "pushall" } }); }

  loadAll();
  root.P3DHub = { k2Report: k2Report, k2Rtc: function () { return k2Rtc; }, k2Local: function () { return k2Me; }, onMessage: onMessage, setLink: setLink, handle: handle, state: normalize, hello: hello, reload: loadAll };
});
