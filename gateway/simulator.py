"""Fake Arduino for testing the gateway and dashboard without hardware.

Speaks exactly the UDP protocol of main/comms.cpp (INTERFACE.md) and copies
the state machine of main/control.c, with a simple tank model:
an open IN valve raises the level, an open OUT valve lowers it.

    python simulator.py                          # gateway on this laptop
    python simulator.py --start-cm 16 --fill 1.5 # start high, slowly "filled by hand"
    python simulator.py --fault-at 30            # 5 s sensor fault after 30 s
"""
from __future__ import annotations

import argparse
import json
import random
import socket
import time

TICK_S = 0.1
STATUS_PERIOD_TICKS = 10
REPLY_WAIT_TICKS = 3
LEVEL_FULL_MM = 200
HYST_MM = 5
VALVE_RATE_MM_S = 4.0       # level change per second with one valve open

RESULT_TEXT = {
    0: "ok",
    1: "manual valve control is only allowed in NORMAL and WARNING",
    2: "interlock: both valves cannot be open at the same time",
    3: "no active alarm to acknowledge",
    4: "invalid thresholds: need crit_low < warn_low < warn_high < crit_high",
    5: "unknown command",
}


class Control:
    """Python copy of control.c (same transitions and outputs)."""

    def __init__(self):
        self.cl, self.wl, self.wh, self.ch = 20, 50, 150, 180
        self.state = "FAULT"
        self.side = None
        self.level = 0
        self.valid_streak = self.invalid_streak = 0
        self.initialising = True
        self.fault_announced = False
        self.acked = False
        self.manual_in = self.manual_out = False
        self.out_in = self.out_out = False
        self.alarm_cond = False

    def in_band(self, lvl):
        return self.wl + HYST_MM <= lvl <= self.wh - HYST_MM

    def classify(self, lvl):
        if lvl >= self.ch or lvl <= self.cl:
            return "CRITICAL"
        if lvl < self.wl or lvl > self.wh:
            return "WARNING"
        return "NORMAL"

    def enter_critical(self):
        self.state, self.acked = "CRITICAL", False
        self.manual_in = self.manual_out = False
        self.side = "HIGH" if self.level >= self.ch else "LOW"

    def enter_fault(self, announced):
        self.state, self.fault_announced, self.acked = "FAULT", announced, False
        self.manual_in = self.manual_out = False
        self.side = None

    def update(self, valid, level):
        if valid:
            self.level = level
            self.valid_streak = min(self.valid_streak + 1, 255)
            self.invalid_streak = 0
        else:
            self.level = 0
            self.invalid_streak = min(self.invalid_streak + 1, 255)
            self.valid_streak = 0

        if self.state != "FAULT":
            if self.invalid_streak >= 3:
                self.enter_fault(True)
            elif valid:
                self.transitions()
        else:
            if self.invalid_streak >= 3:
                self.fault_announced = True
            if self.valid_streak >= 3:
                self.initialising = self.fault_announced = self.acked = False
                self.manual_in = self.manual_out = False
                nxt = self.classify(self.level)
                if nxt == "CRITICAL":
                    self.enter_critical()
                else:
                    self.state = nxt
        self.outputs()

    def transitions(self):
        lvl = self.level
        if self.state == "NORMAL":
            nxt = self.classify(lvl)
            if nxt == "CRITICAL":
                self.enter_critical()
            elif nxt == "WARNING":
                self.state = "WARNING"
        elif self.state == "WARNING":
            if self.classify(lvl) == "CRITICAL":
                self.enter_critical()
            elif self.in_band(lvl):
                self.state = "NORMAL"
        elif self.state == "CRITICAL":
            if lvl >= self.ch:
                self.side = "HIGH"
            elif lvl <= self.cl:
                self.side = "LOW"
            elif self.in_band(lvl):
                self.side = None
            if self.in_band(lvl) and self.acked:
                self.state, self.side = "NORMAL", None
                self.manual_in = self.manual_out = False

    def outputs(self):
        i = o = False
        if self.state in ("NORMAL", "WARNING"):
            i, o = self.manual_in, self.manual_out
        elif self.state == "CRITICAL":
            i, o = self.side == "LOW", self.side == "HIGH"
        self.out_in, self.out_out = i, o
        self.alarm_cond = self.state == "CRITICAL" or (self.state == "FAULT" and self.fault_announced)

    def cmd_valve(self, valve, open_):
        if self.state not in ("NORMAL", "WARNING"):
            return 1
        i, o = self.manual_in, self.manual_out
        if valve == "VIN":
            i = open_
        else:
            o = open_
        if i and o:
            return 2
        self.manual_in, self.manual_out = i, o
        self.outputs()
        return 0

    def cmd_ack(self):
        if not self.alarm_cond:
            return 3
        self.acked = True
        self.outputs()
        return 0

    def set_thresholds(self, cl, wl, wh, ch):
        if not (cl < wl < wh < ch) or not (wl + HYST_MM < wh - HYST_MM):
            return 4
        self.cl, self.wl, self.wh, self.ch = cl, wl, wh, ch
        return 0

    def status(self):
        pct = max(0, min(100, self.level * 100 // LEVEL_FULL_MM))
        return {
            "lvl_mm": self.level, "lvl_pct": pct, "vin": int(self.out_in), "vout": int(self.out_out),
            "mode": self.state, "alarm": int(self.alarm_cond and not self.acked),
            "acked": int(self.alarm_cond and self.acked),
            "fault": int(self.state == "FAULT" and self.fault_announced),
            "init": int(self.initialising), "thr": [self.cl, self.wl, self.wh, self.ch],
        }


def main():
    ap = argparse.ArgumentParser(description="FlowState fake Arduino")
    ap.add_argument("--gateway", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4210)
    ap.add_argument("--start-cm", type=float, default=10.0)
    ap.add_argument("--fill", type=float, default=0.0, help="hand filling in mm/s (negative = draining)")
    ap.add_argument("--fault-at", type=float, default=None, help="seconds until a 5 s sensor fault")
    ap.add_argument("--loss", type=float, default=0.0, help="fraction of packets to drop (0..1)")
    args = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setblocking(False)
    gw = (args.gateway, args.port)

    ctl = Control()
    true_level = args.start_cm * 10
    tick = seq = 0
    last_send = -STATUS_PERIOD_TICKS
    reply_window = 0
    cmd_seq, cmd_res = 0, 0
    last_key = None
    force = False
    t_start = time.monotonic()
    next_t = t_start
    print(f"Fake Arduino -> {gw[0]}:{gw[1]}  (Ctrl+C to stop)")

    while True:
        next_t += TICK_S
        time.sleep(max(0.0, next_t - time.monotonic()))
        tick += 1
        elapsed = time.monotonic() - t_start

        # --- tank model and sensor
        rate = args.fill + (VALVE_RATE_MM_S if ctl.out_in else 0) - (VALVE_RATE_MM_S if ctl.out_out else 0)
        true_level = max(0.0, min(240.0, true_level + rate * TICK_S))
        faulty = args.fault_at is not None and args.fault_at <= elapsed < args.fault_at + 5
        valid = not faulty
        ctl.update(valid, int(round(true_level + random.uniform(-1.5, 1.5))) if valid else 0)

        # --- reply from the gateway (same window as comms.cpp)
        if reply_window > 0:
            reply_window -= 1
            try:
                data, _ = sock.recvfrom(512)
                reply_window = 0
                msg = json.loads(data)
                s = msg.get("cmd_seq", 0)
                if s and s != cmd_seq:
                    c = msg.get("cmd")
                    if c in ("VIN", "VOUT"):
                        cmd_res = ctl.cmd_valve(c, bool(msg.get("val")))
                    elif c == "ACK":
                        cmd_res = ctl.cmd_ack()
                    elif c == "THR":
                        t = msg.get("thr", [0, 0, 0, 0])
                        cmd_res = ctl.set_thresholds(*t)
                    else:
                        cmd_res = 5
                    cmd_seq = s
                    force = True
                    print(f"command {c} {msg.get('val', '')} -> {RESULT_TEXT[cmd_res]}")
            except (BlockingIOError, ConnectionResetError):
                pass

        # --- status packet
        st = ctl.status()
        key = (st["mode"], st["vin"], st["vout"], st["alarm"], st["acked"], st["fault"], st["init"])
        if key != last_key:
            force, last_key = True, key
        if force or tick - last_send >= STATUS_PERIOD_TICKS:
            seq += 1
            pkt = {"seq": seq, "up": tick, **st, "ack": cmd_seq, "res": cmd_res, "why": RESULT_TEXT[cmd_res]}
            if random.random() >= args.loss:
                sock.sendto(json.dumps(pkt, separators=(",", ":")).encode(), gw)
            last_send, reply_window, force = tick, REPLY_WAIT_TICKS, False


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped")
