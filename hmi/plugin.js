// FlowState HMI - runs as a ThingSpeak Plugin (JavaScript pane).
//
// It reads the status channel with HTTP GET and writes commands to the
// command channel with HTTP POST. The Arduino reads those commands with GET.
//
// FILL IN YOUR OWN CHANNEL ID AND KEYS HERE:
var FLOWSTATE = {
  baseUrl: "https://api.thingspeak.com",
  statusChannelId: "STATUS_CHANNEL_ID",   // channel 1 "FlowState status"
  statusReadKey: "STATUS_READ_KEY",       // channel 1, Read API Key
  commandWriteKey: "COMMAND_WRITE_KEY",   // channel 2 "FlowState commands", Write API Key
  paidLicense: true                       // true = paid ThingSpeak (1 update per second), false = free (15 s)
};

// for testing on a laptop (preview.html sets this, the plugin does not)
if (window.FLOWSTATE_TEST) {
  FLOWSTATE = window.FLOWSTATE_TEST;
}

// ThingSpeak accepts 1 update per 15 s (free) or per 1 s (paid license).
// The Arduino must use the same setting (THINGSPEAK_PAID in config.h).
var PAID = FLOWSTATE.paidLicense === true;
var UPLOAD_S = PAID ? 1 : 15;            // how often the Arduino sends its status
var STATUS_EVERY_MS = PAID ? 1000 : 5000; // how often we read the newest status
var CHART_EVERY_MS = PAID ? 5000 : 15000; // how often we read the graph data
var LOST_AFTER_S = 3 * UPLOAD_S;         // 3 missed uploads -> connection lost
var COMMAND_GAP_S = UPLOAD_S;            // 1 command per update interval
var CHART_POINTS = Math.ceil(15 * 60 / UPLOAD_S);   // 15 minutes of data

var STATE_NAMES = ["STARTUP", "NORMAL", "WARNING", "CRITICAL", "FAULT"];
var STATE_COLORS = ["", "ok", "warn", "crit", "fault"];
var PUMP_NAMES = ["stopped", "filling", "draining"];
var CONTROL_NAMES = ["operator (manual)", "SYSTEM (automatic)", "nobody - pump off (safe)"];
var RESULT_TEXT = ["ok", "rejected: manual control only in NORMAL and WARNING",
                   "rejected: no alarm to acknowledge", "rejected: thresholds in wrong order",
                   "rejected: unknown command", "rejected: sensor height out of range"];
var COMMAND_NAMES = { 1: "Fill", 2: "Drain", 3: "Stop", 4: "Acknowledge alarm", 5: "Set thresholds",
                      6: "Set sensor height" };

var last = null;              // newest status entry
var lastReadOk = 0;           // time of the last successful read
var levelHistory = [];             // [time, level cm]
var lastCommandSent = 0;      // time we sent the last command
var waitingFor = null;        // {id, name} of a command the Arduino did not handle yet

function el(id) {
  return document.getElementById(id);
}

// ------------------------------------------------------------ reading
function readStatus() {
  var url = FLOWSTATE.baseUrl + "/channels/" + FLOWSTATE.statusChannelId +
            "/feeds/last.json?status=true&api_key=" + FLOWSTATE.statusReadKey;
  fetch(url, { cache: "no-store" })
    .then(function (r) { return r.json(); })
    .then(function (data) {
      lastReadOk = Date.now();
      if (data && data.entry_id) {
        last = data;
      }
      show();
    })
    .catch(function () {
      show();
    });
}

function readChart() {
  var url = FLOWSTATE.baseUrl + "/channels/" + FLOWSTATE.statusChannelId +
            "/fields/1.json?results=" + CHART_POINTS + "&api_key=" + FLOWSTATE.statusReadKey;
  fetch(url, { cache: "no-store" })
    .then(function (r) { return r.json(); })
    .then(function (data) {
      levelHistory = [];
      (data.feeds || []).forEach(function (f) {
        if (f.field1 !== null) {
          levelHistory.push([new Date(f.created_at).getTime(), parseFloat(f.field1)]);
        }
      });
      drawChart();
    })
    .catch(function () {});
}

// ------------------------------------------------------------ showing
function number(field) {
  return last ? parseInt(last[field], 10) : NaN;
}

function show() {
  var ageS = last ? (Date.now() - new Date(last.created_at).getTime()) / 1000 : 9999;
  var online = last && ageS < LOST_AFTER_S && Date.now() - lastReadOk < 20000;

  el("conn").textContent = online ? "connected" : "connection lost";
  el("conn").className = "pill " + (online ? "ok" : "crit");

  if (!last) {
    setBanner("lost", "No data from the Arduino yet");
    return;
  }

  var state = number("field5");
  var control = number("field4");
  var pump = number("field3");
  var alarm = number("field6");
  var level = parseFloat(last.field1);

  el("level-cm").textContent = isNaN(level) ? "-" : level.toFixed(1);
  el("level-pct").textContent = last.field2;
  el("tank-fill").style.height = Math.min(100, number("field2")) + "%";
  el("state").textContent = STATE_NAMES[state] || "?";
  el("state").className = "pill " + (STATE_COLORS[state] || "");
  el("control").textContent = CONTROL_NAMES[control] || "?";
  el("pump").textContent = PUMP_NAMES[pump] || "?";
  el("pump").className = "pill " + (pump > 0 ? "blue" : "");
  el("status-text").textContent = last.status || "-";

  // the Arduino puts the sensor height in the status text: "sensor 25.0 cm"
  var height = /sensor ([0-9.]+) cm/.exec(last.status || "");
  el("height-now").textContent = height ? height[1] : "-";
  el("updated").textContent = "Last update from the Arduino: " + Math.round(ageS) + " s ago (entry " + last.entry_id + ")";

  // banner: most important message first
  if (!online) {
    setBanner("lost", "Connection lost: no status from the Arduino for " + Math.round(ageS) + " s");
  } else if (state === 4) {
    setBanner("fault", "SENSOR FAULT - pump stopped" + (alarm === 1 ? ". Acknowledge the alarm." : ""));
  } else if (state === 3) {
    setBanner("crit", alarm === 1 ? "CRITICAL level - the system controls the pump. Acknowledge the alarm."
                                  : "CRITICAL - alarm acknowledged, waiting until the level is back in the safe band");
  } else if (state === 2) {
    setBanner("warn", "Warning: level outside the normal band");
  } else {
    setBanner(null, "");
  }

  // buttons
  var waitS = Math.ceil(COMMAND_GAP_S - (Date.now() - lastCommandSent) / 1000);
  var manual = online && control === 0;
  var buttons = document.querySelectorAll(".buttons button");
  for (var i = 0; i < buttons.length; i++) {
    buttons[i].disabled = !manual || waitS > 0;
  }
  var settings = document.querySelectorAll(".setting");   // thresholds and sensor height
  for (var j = 0; j < settings.length; j++) {
    settings[j].disabled = !online || waitS > 0;
  }
  el("ack").classList.toggle("hidden", alarm !== 1);
  el("ack").disabled = !online || waitS > 0;
  if (!online) {
    el("manual-note").textContent = "";
  } else if (!manual) {
    el("manual-note").textContent = "Manual control is off: " + (CONTROL_NAMES[control] || "") + " is in control.";
  } else if (waitS > 0) {
    el("manual-note").textContent = "Next command possible in " + waitS + " s (ThingSpeak limit).";
  } else {
    el("manual-note").textContent = "";
  }

  // did the Arduino handle our command? (field7 = command number, field8 = result)
  if (waitingFor && number("field7") >= waitingFor.id) {
    var result = number("field8");
    el("cmd-result").textContent = waitingFor.name + ": " + (number("field7") === waitingFor.id ? (RESULT_TEXT[result] || "?") : "handled");
    waitingFor = null;
  }
}

function setBanner(kind, text) {
  var b = el("banner");
  if (!kind) {
    b.className = "banner hidden";
    return;
  }
  b.className = "banner " + kind;
  b.textContent = text;
}

// ------------------------------------------------------------ commands
function sendCommand(code, extra) {
  var body = "api_key=" + encodeURIComponent(FLOWSTATE.commandWriteKey) + "&field1=" + code;
  // extra values go in field2, field3, ...
  if (extra) {
    for (var i = 0; i < extra.length; i++) {
      body += "&field" + (i + 2) + "=" + extra[i];
    }
  }
  var name = COMMAND_NAMES[code];
  el("cmd-result").textContent = name + ": sending...";

  fetch(FLOWSTATE.baseUrl + "/update", {
    method: "POST",
    headers: { "Content-Type": "application/x-www-form-urlencoded" },
    body: body
  })
    .then(function (r) { return r.text(); })
    .then(function (text) {
      var id = parseInt(text, 10);
      if (id > 0) {
        lastCommandSent = Date.now();
        waitingFor = { id: id, name: name };
        el("cmd-result").textContent = name + ": sent (#" + id + "), waiting for the Arduino...";
      } else {
        el("cmd-result").textContent = name + ": refused by ThingSpeak (max 1 command per " + COMMAND_GAP_S + " s, or wrong key)";
      }
      show();
    })
    .catch(function () {
      el("cmd-result").textContent = name + ": failed, ThingSpeak not reachable";
    });
}

// ------------------------------------------------------------ chart
function drawChart() {
  var canvas = el("chart");
  var ratio = window.devicePixelRatio || 1;
  var w = canvas.clientWidth;
  var h = canvas.clientHeight;
  canvas.width = w * ratio;
  canvas.height = h * ratio;
  var ctx = canvas.getContext("2d");
  ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
  ctx.clearRect(0, 0, w, h);

  var now = Date.now();
  var t0 = now - 15 * 60 * 1000;
  var maxCm = 25;
  var L = 40, R = 10, T = 10, B = 22;
  function x(t) { return L + (t - t0) / (now - t0) * (w - L - R); }
  function y(cm) { return T + (1 - cm / maxCm) * (h - T - B); }

  ctx.font = "11px Arial";
  ctx.fillStyle = "#66707c";
  ctx.strokeStyle = "#dde2e8";
  ctx.lineWidth = 1;
  for (var cm = 0; cm <= maxCm; cm += 5) {
    ctx.beginPath(); ctx.moveTo(L, y(cm)); ctx.lineTo(w - R, y(cm)); ctx.stroke();
    ctx.fillText(cm + " cm", 2, y(cm) + 4);
  }
  for (var m = 0; m <= 15; m += 5) {
    ctx.fillText(m === 15 ? "now" : "-" + (15 - m) + " min", x(t0 + m * 60000) - 14, h - 6);
  }

  // thresholds from the form (dashed)
  var f = el("thr-form").elements;
  ctx.setLineDash([5, 4]);
  [[f.wl.value, "#c98a00"], [f.wh.value, "#c98a00"], [f.cl.value, "#c62828"], [f.ch.value, "#c62828"]].forEach(function (line) {
    ctx.strokeStyle = line[1];
    ctx.beginPath(); ctx.moveTo(L, y(line[0])); ctx.lineTo(w - R, y(line[0])); ctx.stroke();
  });
  ctx.setLineDash([]);

  // the level
  ctx.strokeStyle = "#2f7fd1";
  ctx.lineWidth = 2;
  ctx.beginPath();
  var previous = null;
  levelHistory.forEach(function (p) {
    if (p[0] < t0) return;
    if (previous && p[0] - previous[0] < 60000) {
      ctx.lineTo(x(p[0]), y(p[1]));
    } else {
      ctx.moveTo(x(p[0]), y(p[1]));     // gap of more than 1 minute: new line
    }
    previous = p;
  });
  ctx.stroke();
}

// ------------------------------------------------------------ start
window.addEventListener("load", function () {
  var buttons = document.querySelectorAll("button[data-cmd]");
  for (var i = 0; i < buttons.length; i++) {
    buttons[i].addEventListener("click", function (event) {
      sendCommand(parseInt(event.target.getAttribute("data-cmd"), 10), null);
    });
  }

  el("thr-form").addEventListener("submit", function (event) {
    event.preventDefault();
    var f = event.target.elements;
    var mm = [f.cl.value, f.wl.value, f.wh.value, f.ch.value].map(function (v) {
      return Math.round(parseFloat(v) * 10);   // cm -> mm
    });
    sendCommand(5, mm);
  });

  el("height-form").addEventListener("submit", function (event) {
    event.preventDefault();
    var cm = parseFloat(event.target.elements.height.value);
    if (isNaN(cm)) {
      el("cmd-result").textContent = "Fill in the sensor height in cm";
      return;
    }
    sendCommand(6, [Math.round(cm * 10)]);     // cm -> mm
  });

  window.addEventListener("resize", drawChart);
  readStatus();
  readChart();
  setInterval(readStatus, STATUS_EVERY_MS);
  setInterval(readChart, CHART_EVERY_MS);
  setInterval(show, 1000);                     // countdown and "s ago" text
});
