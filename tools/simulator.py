"""Fake Arduino: test the ThingSpeak protocol and the HMI without hardware.

It does what main/ does: every 100 ms a cycle (state machine + pump with the
same rules as statemachine.c and pump.c), every 15 s an HTTP POST of the
status, every 3 s an HTTP GET of the newest command. The "tank" is a simple
model: the pump fills or drains 4 mm per second.

With the fake server (no internet):
    python tools/fake_thingspeak.py --min-gap 2
    python tools/simulator.py --upload 2 --start-cm 12

With the real ThingSpeak (use your own keys, never commit them):
    python tools/simulator.py --base https://api.thingspeak.com --status-key ... --cmd-channel ... --cmd-key ...
"""
import argparse
import json
import random
import time
import urllib.error
import urllib.parse
import urllib.request

STARTUP, NORMAL, WARNING, CRITICAL, FAULT = 0, 1, 2, 3, 4
STATE_NAMES = ["STARTUP", "NORMAL", "WARNING", "CRITICAL", "FAULT"]
STOP, FILL, DRAIN = 0, 1, 2
PUMP_NAMES = ["stopped", "filling", "draining"]
OK, WRONG_STATE, NO_ALARM, BAD_THRESHOLDS, UNKNOWN, BAD_HEIGHT = 0, 1, 2, 3, 4, 5
RESULT_TEXT = ["ok", "rejected: manual control only in NORMAL and WARNING",
               "rejected: no alarm to acknowledge", "rejected: thresholds in wrong order",
               "rejected: unknown command", "rejected: sensor height out of range"]
HYST = 5
FULL = 200


class StateMachine:
    """Python copy of main/statemachine.c"""

    def __init__(self):
        self.cl, self.wl, self.wh, self.ch = 20, 50, 150, 180
        self.state, self.side, self.level = STARTUP, None, 0
        self.good = self.bad = 0
        self.acked = False
        self.operator = STOP

    def in_band(self, lvl):
        return self.wl + HYST <= lvl <= self.wh - HYST

    def state_for(self, lvl):
        if lvl >= self.ch or lvl <= self.cl:
            return CRITICAL
        if lvl < self.wl or lvl > self.wh:
            return WARNING
        return NORMAL

    def to_critical(self):
        self.state, self.acked, self.operator = CRITICAL, False, STOP
        self.side = "HIGH" if self.level >= self.ch else "LOW"

    def to_fault(self):
        self.state, self.acked, self.operator, self.side = FAULT, False, STOP, None

    def to_level_state(self):
        self.operator, self.acked = STOP, False
        nxt = self.state_for(self.level)
        if nxt == CRITICAL:
            self.to_critical()
        else:
            self.state = nxt

    def update(self, valid, level):
        if valid:
            self.level, self.good, self.bad = level, self.good + 1, 0
        else:
            self.bad, self.good = self.bad + 1, 0
        if self.state in (STARTUP, FAULT):
            if self.good >= 3:
                self.to_level_state()
            elif self.state == STARTUP and self.bad >= 3:
                self.to_fault()
        elif self.bad >= 3:
            self.to_fault()
        elif valid:
            lvl = self.level
            if self.state == NORMAL:
                nxt = self.state_for(lvl)
                if nxt == CRITICAL:
                    self.to_critical()
                elif nxt == WARNING:
                    self.state = WARNING
            elif self.state == WARNING:
                if self.state_for(lvl) == CRITICAL:
                    self.to_critical()
                elif self.in_band(lvl):
                    self.state = NORMAL
            elif self.state == CRITICAL:
                if lvl >= self.ch:
                    self.side = "HIGH"
                elif lvl <= self.cl:
                    self.side = "LOW"
                elif self.in_band(lvl):
                    self.side = None
                if self.in_band(lvl) and self.acked:
                    self.state, self.side, self.operator = NORMAL, None, STOP

    def pump(self):
        if self.state in (NORMAL, WARNING):
            return self.operator
        if self.state == CRITICAL:
            return DRAIN if self.side == "HIGH" else (FILL if self.side == "LOW" else STOP)
        return STOP

    def control(self):
        return 0 if self.state in (NORMAL, WARNING) else (1 if self.state == CRITICAL else 2)

    def alarm(self):
        if self.state in (CRITICAL, FAULT):
            return 2 if self.acked else 1
        return 0

    def cmd_pump(self, direction):
        if self.state not in (NORMAL, WARNING):
            return WRONG_STATE
        self.operator = direction
        return OK

    def cmd_ack(self):
        if self.state not in (CRITICAL, FAULT):
            return NO_ALARM
        self.acked = True
        return OK

    def cmd_thresholds(self, cl, wl, wh, ch):
        if not (cl < wl < wh < ch) or wl + HYST >= wh - HYST:
            return BAD_THRESHOLDS
        self.cl, self.wl, self.wh, self.ch = cl, wl, wh, ch
        return OK


class Pump:
    """Python copy of main/pump.c: turning around always goes through STOP"""

    def __init__(self):
        self.direction = STOP

    def update(self, wanted):
        if wanted == self.direction:
            return
        if self.direction != STOP and wanted != STOP:
            self.direction = STOP
            return
        self.direction = wanted


def http(url, data=None):
    try:
        body = urllib.parse.urlencode(data).encode() if data is not None else None
        with urllib.request.urlopen(urllib.request.Request(url, data=body), timeout=5) as r:
            return r.read().decode()
    except (urllib.error.URLError, OSError) as e:
        print(f"  HTTP failed: {e}")
        return None


def main():
    ap = argparse.ArgumentParser(description="FlowState fake Arduino (ThingSpeak protocol)")
    ap.add_argument("--base", default="http://127.0.0.1:9100")
    ap.add_argument("--status-key", default="STATUSWRITE")
    ap.add_argument("--cmd-channel", default="1002")
    ap.add_argument("--cmd-key", default="CMDREAD")
    ap.add_argument("--upload", type=float, default=15.0, help="seconds between status uploads")
    ap.add_argument("--poll", type=float, default=3.0, help="seconds between command reads")
    ap.add_argument("--start-cm", type=float, default=12.0)
    ap.add_argument("--fault-at", type=float, default=None, help="seconds until a 5 s sensor fault")
    args = ap.parse_args()

    sm, pump = StateMachine(), Pump()
    sensor_height = 250                     # mm, like SENSOR_TO_BOTTOM_MM
    water = args.start_cm * 10
    last_cmd_id, last_result = -1, OK
    t_start = time.monotonic()
    next_tick = t_start
    next_upload, next_poll = 0.0, 0.0
    print(f"Fake Arduino -> {args.base}  (Ctrl+C to stop)")

    while True:
        next_tick += 0.1
        time.sleep(max(0.0, next_tick - time.monotonic()))
        t = time.monotonic() - t_start

        # ---- the 100 ms cycle (what cycle.c does in the interrupt)
        water += {STOP: 0, FILL: 0.4, DRAIN: -0.4}[pump.direction]
        water = max(0.0, min(240.0, water))
        broken = args.fault_at is not None and args.fault_at <= t < args.fault_at + 5
        sm.update(not broken, int(round(water + random.uniform(-1, 1))))
        pump.update(sm.pump())

        # ---- communication (what thingspeak.c does in the main loop)
        if t >= next_upload:
            next_upload = t + args.upload
            lvl = sm.level
            status = (f"{STATE_NAMES[sm.state]} | pump {PUMP_NAMES[pump.direction]} | "
                      f"sensor {sensor_height // 10}.{sensor_height % 10} cm | cmd {max(last_cmd_id, 0)} {RESULT_TEXT[last_result]}")
            reply = http(args.base + "/update", {
                "api_key": args.status_key, "field1": f"{lvl // 10}.{lvl % 10}",
                "field2": max(0, min(100, lvl * 100 // FULL)), "field3": pump.direction,
                "field4": sm.control(), "field5": sm.state, "field6": sm.alarm(),
                "field7": max(last_cmd_id, 0), "field8": last_result, "status": status})
            print(f"{t:6.1f}s POST status: {STATE_NAMES[sm.state]} {lvl / 10:.1f} cm, "
                  f"pump {PUMP_NAMES[pump.direction]} -> entry {reply}")
        elif t >= next_poll:
            next_poll = t + args.poll
            reply = http(f"{args.base}/channels/{args.cmd_channel}/feeds/last.json?api_key={args.cmd_key}")
            if reply is None:
                continue
            if reply.strip() == "-1":
                last_cmd_id = max(last_cmd_id, 0)
                continue
            entry = json.loads(reply)
            cid = entry.get("entry_id", 0)
            if last_cmd_id < 0:
                last_cmd_id = cid            # old command from before the restart: skip
                continue
            if cid <= last_cmd_id:
                continue
            last_cmd_id = cid
            code = int(entry.get("field1") or 0)
            if code in (1, 2, 3):
                last_result = sm.cmd_pump({1: FILL, 2: DRAIN, 3: STOP}[code])
            elif code == 4:
                last_result = sm.cmd_ack()
            elif code == 5:
                try:
                    last_result = sm.cmd_thresholds(*[int(entry[f"field{i}"]) for i in range(2, 6)])
                except (TypeError, ValueError, KeyError):
                    last_result = BAD_THRESHOLDS
            elif code == 6:
                try:
                    h = int(entry["field2"])
                except (TypeError, ValueError, KeyError):
                    h = -1
                if 100 <= h <= 1000:
                    sensor_height, last_result = h, OK
                else:
                    last_result = BAD_HEIGHT
            else:
                last_result = UNKNOWN
            print(f"{t:6.1f}s GET command #{cid} code {code} -> {RESULT_TEXT[last_result]}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped")
