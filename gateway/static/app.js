// FlowState dashboard - polls the gateway once per second (N3).
"use strict";

const POLL_MS = 1000;
const LOST_AFTER_MS = 3000;         // "connection lost" after 3 s without a reply
const GRAPH_SECONDS = 600;          // 10-minute level graph
const MODE_CLASS = { NORMAL: "ok", WARNING: "warn", CRITICAL: "crit", FAULT: "fault" };

const $ = (id) => document.getElementById(id);
let lastOk = 0;                     // time of the last successful gateway reply
let snap = null;                    // last /api/status answer
let history = [];                   // [unix_time, lvl_mm, mode]
let lastSeq = null;
let lastEventId = 0;
let busy = false;
let thrFilled = false;

// ------------------------------------------------------------------ polling
async function getJSON(url, timeoutMs = 2500) {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    const r = await fetch(url, { signal: ctrl.signal, cache: "no-store" });
    return await r.json();
  } finally {
    clearTimeout(timer);
  }
}

async function poll() {
  try {
    snap = await getJSON("/api/status");
    lastOk = Date.now();
    const st = snap.status;
    if (st && snap.online && st.seq !== lastSeq) {
      lastSeq = st.seq;
      history.push([snap.server_time - (snap.age_s || 0), st.lvl_mm, st.mode]);
    }
    const events = await getJSON(`/api/events?since=${lastEventId}`);
    addEvents(events);
  } catch (e) {
    // gateway unreachable: render() shows "connection lost" after 3 s
  }
  render();
}

async function loadHistory() {
  try {
    history = await getJSON(`/api/history?seconds=${GRAPH_SECONDS}`);
  } catch (e) { history = []; }
}

// ---------------------------------------------------------------- rendering
function render() {
  const gatewayLost = Date.now() - lastOk > LOST_AFTER_MS;
  const online = !gatewayLost && snap && snap.online;
  const st = snap && snap.status;

  // connection pill + banner
  const conn = $("conn");
  conn.textContent = online ? "connected" : "connection lost";
  conn.className = "pill " + (online ? "ok" : "crit");

  let banner = null;
  if (gatewayLost) banner = ["lost", "Connection lost: the gateway is not responding"];
  else if (!snap.online) banner = ["lost", "Connection lost: no data from the Arduino for more than 3 s"];
  else if (st.fault) banner = ["fault", "Sensor fault: both valves closed"];
  else if (st.mode === "CRITICAL") banner = ["crit", st.alarm ? "CRITICAL level - system controls the valves. Acknowledge the alarm."
                                                                : "CRITICAL level - alarm acknowledged, waiting for the level to return to the safe band"];
  else if (st.mode === "WARNING") banner = ["warn", "Warning: level outside the normal band"];
  const b = $("banner");
  b.classList.toggle("hidden", !banner);
  if (banner) { b.className = "banner " + banner[0]; b.textContent = banner[1]; }

  if (st) {
    $("lvl-cm").textContent = (st.lvl_mm / 10).toFixed(1);
    $("lvl-pct").textContent = st.lvl_pct;
    $("tank-fill").style.height = Math.min(100, st.lvl_pct) + "%";
    const mode = st.init ? "STARTING" : st.mode;
    $("mode").textContent = mode;
    $("mode").className = "pill " + (MODE_CLASS[st.mode] || "");
    setValve("vin", st.vin);
    setValve("vout", st.vout);
    $("ack").classList.toggle("hidden", !st.alarm);
    if (!thrFilled && Array.isArray(st.thr)) fillThresholds(st.thr);
  }

  // Manual valve control only in NORMAL / WARNING (F4, F8)
  const manual = online && st && !st.init && (st.mode === "NORMAL" || st.mode === "WARNING");
  document.querySelectorAll(".valve button").forEach((btn) => { btn.disabled = !manual || busy; });
  $("ack").disabled = !online || busy;
  $("valve-note").textContent = online && !manual && st
    ? `Manual control is disabled in ${st.init ? "start-up" : st.mode}.` : "";

  $("footer").textContent = snap
    ? `Packets: ${snap.packets}, lost: ${snap.lost_packets}` + (snap.arduino ? `, Arduino ${snap.arduino}` : "")
    : "";

  drawChart();
}

function setValve(id, open) {
  const el = $(id);
  el.textContent = open ? "OPEN" : "CLOSED";
  el.className = "pill " + (open ? "ok" : "");
}

// ----------------------------------------------------------------- commands
async function sendCommand(body, label) {
  if (busy) return;
  busy = true;
  $("cmd-result").textContent = `${label}: sending…`;
  render();
  try {
    const r = await fetch("/api/command", {
      method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body),
    });
    const res = await r.json();
    $("cmd-result").textContent = res.ok ? `${label}: done` : `${label}: rejected – ${res.why}`;
  } catch (e) {
    $("cmd-result").textContent = `${label}: failed – gateway not reachable`;
  }
  busy = false;
  poll();
}

document.querySelectorAll("button[data-cmd]").forEach((btn) => {
  btn.addEventListener("click", () => {
    const cmd = btn.dataset.cmd;
    if (cmd === "ACK") return sendCommand({ cmd }, "Acknowledge alarm");
    const val = Number(btn.dataset.val);
    sendCommand({ cmd, val }, `${val ? "Open" : "Close"} valve ${cmd.slice(1)}`);
  });
});

// --------------------------------------------------------------- thresholds
function fillThresholds(thr) {
  const f = $("thr-form");
  ["cl", "wl", "wh", "ch"].forEach((k, i) => { f.elements[k].value = (thr[i] / 10).toString(); });
  thrFilled = true;
}

$("thr-form").addEventListener("submit", (ev) => {
  ev.preventDefault();
  const f = ev.target;
  const thr = ["cl", "wl", "wh", "ch"].map((k) => Math.round(Number(f.elements[k].value) * 10));
  sendCommand({ cmd: "THR", thr }, "Set thresholds").then(() => { thrFilled = false; });
});

// ---------------------------------------------------------------- event log
function addEvents(events) {
  const ul = $("events");
  for (const e of events) {
    lastEventId = Math.max(lastEventId, e.id);
    const li = document.createElement("li");
    const t = new Date(e.t * 1000).toLocaleTimeString();
    li.innerHTML = `<time>${t}</time>`;
    li.appendChild(document.createTextNode(e.text));
    ul.prepend(li);
  }
  while (ul.children.length > 200) ul.lastChild.remove();
}

// -------------------------------------------------------------------- chart
function drawChart() {
  const canvas = $("chart");
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (canvas.width !== w * dpr) { canvas.width = w * dpr; canvas.height = h * dpr; }
  const ctx = canvas.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);

  const now = snap ? snap.server_time + (Date.now() - lastOk) / 1000 : Date.now() / 1000;
  const t0 = now - GRAPH_SECONDS;
  history = history.filter((p) => p[0] >= t0 - 5);
  const thr = (snap && snap.status && snap.status.thr) || [20, 50, 150, 180];
  const yMax = Math.max(200, thr[3] + 30, ...history.map((p) => p[1] + 10));

  const L = 40, R = 10, T = 10, B = 22;
  const x = (t) => L + ((t - t0) / GRAPH_SECONDS) * (w - L - R);
  const y = (mm) => T + (1 - mm / yMax) * (h - T - B);

  // axes and grid
  ctx.font = "11px system-ui"; ctx.fillStyle = "#66707c"; ctx.strokeStyle = "#dde2e8"; ctx.lineWidth = 1;
  for (let cm = 0; cm * 10 <= yMax; cm += 5) {
    ctx.beginPath(); ctx.moveTo(L, y(cm * 10)); ctx.lineTo(w - R, y(cm * 10)); ctx.stroke();
    ctx.fillText(cm + " cm", 2, y(cm * 10) + 4);
  }
  for (let m = 0; m <= 10; m += 2) {
    ctx.fillText(m === 10 ? "now" : `-${10 - m} min`, x(t0 + m * 60) - 14, h - 6);
  }

  // thresholds: warning dashed orange, critical dashed red
  ctx.setLineDash([5, 4]);
  [[thr[1], "#c98a00"], [thr[2], "#c98a00"], [thr[0], "#c62828"], [thr[3], "#c62828"]].forEach(([mm, c]) => {
    ctx.strokeStyle = c; ctx.beginPath(); ctx.moveTo(L, y(mm)); ctx.lineTo(w - R, y(mm)); ctx.stroke();
  });
  ctx.setLineDash([]);

  // level line, broken where data is missing (> 3 s gap) or in FAULT
  ctx.strokeStyle = "#2f7fd1"; ctx.lineWidth = 2; ctx.beginPath();
  let prev = null;
  for (const p of history) {
    if (p[2] === "FAULT") { prev = null; continue; }
    if (prev && p[0] - prev[0] <= 3) ctx.lineTo(x(p[0]), y(p[1]));
    else ctx.moveTo(x(p[0]), y(p[1]));
    prev = p;
  }
  ctx.stroke();
}

// --------------------------------------------------------------------- start
window.addEventListener("resize", drawChart);
loadHistory().then(() => { poll(); setInterval(poll, POLL_MS); });
