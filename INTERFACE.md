# FlowState - communication interface (Arduino ↔ gateway ↔ dashboard)

This document is the **contract** between the firmware and the dashboard.
The measuring and control code may change, but as long as both sides keep to
this contract, the dashboard keeps working.

```
 Arduino MKR WiFi 1010                 Laptop (gateway.py)                 Browser
 ┌────────────────────┐   UDP 4210    ┌──────────────────────┐   HTTP     ┌───────────┐
 │ control.c (FSM)    │ ── status ──► │ latest status        │ ◄─ poll ── │ dashboard │
 │ comms.c            │ ◄─ command ── │ history (10+ min)    │ ── JSON ─► │ (1 Hz)    │
 │  (Wi-Fi, low power)│   in reply    │ event log, commands  │ ◄─ POST ── │           │
 └────────────────────┘               └──────────────────────┘            └───────────┘
```

## 1. Design choices (energy)

| Choice | Why |
|---|---|
| Arduino is a UDP **client**, not a web server | No TCP handshake per update, no listening server; the SAMD21 only talks to the Wi-Fi module when it sends |
| `WiFi.lowPowerMode()` (modem sleep) | The radio sleeps between router beacons; most of the board's current is in the radio |
| Status at 1 Hz + immediately on change | Meets N3 (1 s refresh) and gives instant feedback on valve/mode changes |
| Commands travel in the **reply** to a status packet | The Arduino does not have to listen continuously; worst-case command latency ≈ 1 s |
| History, graph and event log on the gateway | No RAM or CPU on the Arduino for logging (F11) |
| Safety logic stays on the Arduino | Critical response (N2) and interlock (F2) work without Wi-Fi |

## 2. Arduino → gateway: status packet

Sent as one UDP datagram (JSON, ~170 bytes) to `GATEWAY_IP:GATEWAY_PORT`
every `STATUS_PERIOD_TICKS` (10 × 100 ms = 1 s) and **immediately** when the
mode, a valve, the alarm, the fault flag or a command result changes.

```json
{"seq":1234,"up":56789,"lvl_mm":123,"lvl_pct":61,"vin":0,"vout":1,
 "mode":"WARNING","alarm":0,"acked":0,"fault":0,"init":0,
 "thr":[20,50,150,180],"ack":17,"res":0,"why":"ok"}
```

| Field | Type | Meaning |
|---|---|---|
| `seq` | uint | Packet counter (gateway uses gaps to count lost packets) |
| `up` | uint | Uptime in 100 ms ticks |
| `lvl_mm` | int | Filtered water height in mm (the value the state machine uses) |
| `lvl_pct` | 0-100 | Fill percentage |
| `vin`, `vout` | 0/1 | Valve IN / OUT open (actual output) |
| `mode` | string | `NORMAL`, `WARNING`, `CRITICAL`, `FAULT` |
| `alarm` | 0/1 | Alarm active and not yet acknowledged |
| `acked` | 0/1 | Alarm condition still present but acknowledged |
| `fault` | 0/1 | Sensor fault confirmed (F9) |
| `init` | 0/1 | Power-up, waiting for 3 valid readings |
| `thr` | [4 int] | Active thresholds in mm: crit_low, warn_low, warn_high, crit_high |
| `ack` | uint | `cmd_seq` of the last command the Arduino processed (0 = none) |
| `res` | int | Result of that command: 0 = ok, otherwise a reject code |
| `why` | string | Readable result / reject reason |

Reject codes: `1` wrong state (only NORMAL/WARNING), `2` interlock (both
valves open), `3` no alarm to acknowledge, `4` invalid thresholds,
`5` unknown command.

## 3. Gateway → Arduino: reply

The gateway answers **every** status packet with one datagram, to the address
and port the packet came from. No pending command:

```json
{}
```

A pending command:

```json
{"cmd_seq":18,"cmd":"VIN","val":1}
{"cmd_seq":19,"cmd":"VOUT","val":0}
{"cmd_seq":20,"cmd":"ACK"}
{"cmd_seq":21,"cmd":"THR","thr":[20,50,150,180]}
```

Rules:
- The Arduino executes a command **once**: only when `cmd_seq` differs from the
  last one it processed. Then it sends a status packet immediately with
  `ack = cmd_seq` and the result.
- The gateway keeps repeating the same command in every reply until `ack`
  matches (so a lost UDP packet is harmless), or until 5 s have passed
  (result `timeout`).
- One command at a time.
- The Arduino is the authority: it accepts or rejects every command with the
  state machine's rules (F2, F4, F8).

## 4. Browser ↔ gateway: HTTP API

| Method | Path | Answer |
|---|---|---|
| GET | `/` | Dashboard page |
| GET | `/api/status` | Latest status + `online` (packet within the last 3 s), `age_s`, `lost_packets` |
| GET | `/api/history?seconds=600` | `[[unix_time, lvl_mm, mode], …]` |
| GET | `/api/events?since=<id>` | Event log (mode changes, valves, alarms, faults, commands, connection) |
| POST | `/api/command` | Body `{"cmd":"VIN","val":1}`, `{"cmd":"VOUT","val":0}`, `{"cmd":"ACK"}` or `{"cmd":"THR","thr":[cl,wl,wh,ch]}`. Waits for the Arduino's answer (≤ 5 s) and returns `{"ok":true/false,"res":code,"why":"…"}` |

The dashboard polls `/api/status` every second and shows **connection lost**
when the gateway does not answer for 3 s or reports `online: false`.

## 5. What the firmware must provide

`main/comms.c` (plain C) only uses this API from `control.h` / `hal.h`, so a
rewrite of the measuring code does not affect it:

- `control_get_status(control_status_t *)`
- `control_cmd_valve(valve_id_t, bool)`, `control_cmd_ack()`,
  `control_set_thresholds(...)`, `control_result_text(...)`
- `hal_set_wifi_active(true)` (Wi-Fi needs IDLE sleep: `millis()` stops in STANDBY)

The WiFiNINA library is C++ and cannot be called from a `.c` file. Its few
calls are wrapped in seven `net_*` functions (declared in `comms.h`,
implemented in `main.ino`, which is compiled as C++ anyway). They must stay in
`main.ino` when it is rewritten.

And in `main.ino`, once per 100 ms sample, after the state machine has run:

```c
if (comms_step(hal_tick())) {   /* true = a command changed the outputs */
  outputs_update();
}
```
