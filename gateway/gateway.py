"""FlowState gateway: UDP link to the Arduino + HTTP server for the dashboard.

Runs on the laptop. Python standard library only, no pip install needed.

    python gateway.py                 # UDP 4210, dashboard on http://localhost:8080
    python gateway.py --http-port 8000 --udp-port 4210

See ../INTERFACE.md for the message formats.
"""
from __future__ import annotations

import argparse
import csv
import json
import socket
import threading
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

ONLINE_TIMEOUT_S = 3.0      # no packet for 3 s -> Arduino offline
COMMAND_TIMEOUT_S = 5.0     # no ack within 5 s -> command failed
HISTORY_SECONDS = 15 * 60   # keep a bit more than the 10 min the graph needs
EVENT_LOG_SIZE = 500        # ring buffer (requirement: >= 100 events)

STATIC_DIR = Path(__file__).parent / "static"
VALID_COMMANDS = {"VIN", "VOUT", "ACK", "THR"}


class Gateway:
    """All shared state; every access goes through self.lock."""

    def __init__(self, log_dir: Path | None):
        self.lock = threading.Lock()
        self.status: dict | None = None
        self.last_rx = 0.0
        self.arduino_addr: tuple[str, int] | None = None
        self.was_online = False
        self.last_seq: int | None = None
        self.packets = 0
        self.lost_packets = 0

        self.history: deque[list] = deque()
        self.events: deque[dict] = deque(maxlen=EVENT_LOG_SIZE)
        self.next_event_id = 1

        # Start command numbers from the clock so a gateway restart never
        # reuses a number the Arduino has already processed.
        self.next_cmd_seq = int(time.time()) % 1_000_000 + 1
        self.pending: dict | None = None   # {"seq", "msg", "t0", "done", "result"}

        self.csv_writer = None
        if log_dir is not None:
            log_dir.mkdir(parents=True, exist_ok=True)
            path = log_dir / time.strftime("events_%Y%m%d_%H%M%S.csv")
            self.csv_file = open(path, "w", newline="", encoding="utf-8")
            self.csv_writer = csv.writer(self.csv_file)
            self.csv_writer.writerow(["time", "type", "text"])
            print(f"Event log: {path}")

    # ------------------------------------------------------------- events
    def _event(self, kind: str, text: str) -> None:
        now = time.time()
        self.events.append({"id": self.next_event_id, "t": now, "type": kind, "text": text})
        self.next_event_id += 1
        if self.csv_writer is not None:
            self.csv_writer.writerow([time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(now)), kind, text])
            self.csv_file.flush()

    def _diff_events(self, old: dict | None, new: dict) -> None:
        """Log what changed between two status packets (F11)."""
        if old is None or old.get("mode") != new.get("mode"):
            kind = {"WARNING": "warning", "CRITICAL": "alarm", "FAULT": "fault"}.get(new.get("mode"), "mode")
            self._event(kind, f"Mode {new.get('mode')} (level {new.get('lvl_mm', 0) / 10:.1f} cm)")
        for key, name in (("vin", "Valve IN"), ("vout", "Valve OUT")):
            if old is not None and old.get(key) != new.get(key):
                self._event("valve", f"{name} {'opened' if new.get(key) else 'closed'}")
        if old is not None:
            if not old.get("alarm") and new.get("alarm"):
                self._event("alarm", "Alarm raised")
            if old.get("alarm") and new.get("acked"):
                self._event("alarm", "Alarm acknowledged")
            if not old.get("fault") and new.get("fault"):
                self._event("fault", "Sensor fault")
            if old.get("fault") and not new.get("fault"):
                self._event("fault", "Sensor fault cleared")

    # ---------------------------------------------------------- UDP side
    def on_status(self, msg: dict, addr: tuple[str, int]) -> bytes:
        """Handle one status packet and return the reply datagram."""
        now = time.time()
        with self.lock:
            seq = msg.get("seq")
            if isinstance(seq, int):
                if self.last_seq is not None and seq > self.last_seq + 1:
                    self.lost_packets += seq - self.last_seq - 1
                if self.last_seq is not None and seq < self.last_seq:
                    self._event("connection", "Arduino restarted")
                self.last_seq = seq
            self.packets += 1

            if not self.was_online:
                self._event("connection", f"Arduino online ({addr[0]})")
                self.was_online = True

            self._diff_events(self.status, msg)
            self.status = msg
            self.last_rx = now
            self.arduino_addr = addr

            self.history.append([round(now, 1), msg.get("lvl_mm", 0), msg.get("mode", "")])
            while self.history and self.history[0][0] < now - HISTORY_SECONDS:
                self.history.popleft()

            pend = self.pending
            if pend is not None and not pend["done"] and msg.get("ack") == pend["seq"]:
                ok = msg.get("res") == 0
                pend["result"] = {"ok": ok, "res": msg.get("res"), "why": msg.get("why", "")}
                pend["done"] = True
                pend["event"].set()
                self._event("command", f"{self._describe(pend['msg'])}: {'done' if ok else 'rejected - ' + str(msg.get('why'))}")

            if pend is not None and not pend["done"]:
                return json.dumps(pend["msg"], separators=(",", ":")).encode()
        return b"{}"

    def check_timeouts(self) -> None:
        now = time.time()
        with self.lock:
            if self.was_online and now - self.last_rx > ONLINE_TIMEOUT_S:
                self.was_online = False
                self._event("connection", "Arduino offline (no packet for 3 s)")
            pend = self.pending
            if pend is not None and not pend["done"] and now - pend["t0"] > COMMAND_TIMEOUT_S:
                pend["result"] = {"ok": False, "res": -1, "why": "timeout: no answer from the Arduino"}
                pend["done"] = True
                pend["event"].set()
                self._event("command", f"{self._describe(pend['msg'])}: timeout")

    # --------------------------------------------------------- HTTP side
    @staticmethod
    def _describe(msg: dict) -> str:
        cmd = msg.get("cmd")
        if cmd in ("VIN", "VOUT"):
            return f"Command: {'open' if msg.get('val') else 'close'} valve {cmd[1:]}"
        if cmd == "ACK":
            return "Command: acknowledge alarm"
        if cmd == "THR":
            return f"Command: set thresholds {msg.get('thr')}"
        return f"Command {cmd}"

    def submit_command(self, body: dict) -> tuple[int, dict]:
        cmd = body.get("cmd")
        if cmd not in VALID_COMMANDS:
            return 400, {"ok": False, "why": f"unknown command {cmd!r}"}
        msg: dict = {"cmd_seq": 0, "cmd": cmd}
        if cmd in ("VIN", "VOUT"):
            msg["val"] = 1 if body.get("val") else 0
        if cmd == "THR":
            thr = body.get("thr")
            if not (isinstance(thr, list) and len(thr) == 4 and all(isinstance(x, int) for x in thr)):
                return 400, {"ok": False, "why": "thr must be 4 integers in mm"}
            msg["thr"] = thr

        with self.lock:
            if time.time() - self.last_rx > ONLINE_TIMEOUT_S:
                return 503, {"ok": False, "why": "Arduino offline"}
            if self.pending is not None and not self.pending["done"]:
                return 409, {"ok": False, "why": "another command is still pending"}
            msg["cmd_seq"] = self.next_cmd_seq
            self.next_cmd_seq += 1
            pend = {"seq": msg["cmd_seq"], "msg": msg, "t0": time.time(),
                    "done": False, "result": None, "event": threading.Event()}
            self.pending = pend

        pend["event"].wait(COMMAND_TIMEOUT_S + 1.0)
        with self.lock:
            result = pend["result"] or {"ok": False, "res": -1, "why": "timeout"}
        return 200, result

    def snapshot(self) -> dict:
        with self.lock:
            age = time.time() - self.last_rx if self.last_rx else None
            return {
                "status": self.status,
                "online": age is not None and age <= ONLINE_TIMEOUT_S,
                "age_s": None if age is None else round(age, 1),
                "packets": self.packets,
                "lost_packets": self.lost_packets,
                "arduino": self.arduino_addr[0] if self.arduino_addr else None,
                "server_time": time.time(),
            }

    def get_history(self, seconds: float) -> list:
        cutoff = time.time() - seconds
        with self.lock:
            return [p for p in self.history if p[0] >= cutoff]

    def get_events(self, since: int) -> list:
        with self.lock:
            return [e for e in self.events if e["id"] > since]


# ------------------------------------------------------------------ threads
def udp_loop(gw: Gateway, port: int) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", port))
    sock.settimeout(0.5)
    print(f"UDP: listening for the Arduino on port {port}")
    while True:
        try:
            data, addr = sock.recvfrom(512)
        except socket.timeout:
            gw.check_timeouts()
            continue
        try:
            msg = json.loads(data.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            continue                       # not a FlowState packet
        if not isinstance(msg, dict) or "mode" not in msg:
            continue
        sock.sendto(gw.on_status(msg, addr), addr)
        gw.check_timeouts()


def make_handler(gw: Gateway):
    content_types = {".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8",
                     ".css": "text/css; charset=utf-8", ".svg": "image/svg+xml"}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):   # keep the console quiet
            pass

        def _send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _json(self, code: int, obj) -> None:
            self._send(code, json.dumps(obj).encode(), "application/json")

        def do_GET(self):
            url = urlparse(self.path)
            q = parse_qs(url.query)
            if url.path == "/api/status":
                return self._json(200, gw.snapshot())
            if url.path == "/api/history":
                secs = float(q.get("seconds", ["600"])[0])
                return self._json(200, gw.get_history(secs))
            if url.path == "/api/events":
                since = int(q.get("since", ["0"])[0])
                return self._json(200, gw.get_events(since))
            name = "index.html" if url.path in ("/", "") else url.path.lstrip("/")
            file = (STATIC_DIR / name).resolve()
            if STATIC_DIR.resolve() not in file.parents or not file.is_file():
                return self._send(404, b"not found", "text/plain")
            self._send(200, file.read_bytes(), content_types.get(file.suffix, "application/octet-stream"))

        def do_POST(self):
            if urlparse(self.path).path != "/api/command":
                return self._send(404, b"not found", "text/plain")
            try:
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length) or b"{}")
            except (ValueError, json.JSONDecodeError):
                return self._json(400, {"ok": False, "why": "invalid JSON"})
            code, result = gw.submit_command(body if isinstance(body, dict) else {})
            self._json(code, result)

    return Handler


def local_ips() -> list[str]:
    try:
        return sorted({info[4][0] for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)})
    except socket.gaierror:
        return []


def main() -> None:
    ap = argparse.ArgumentParser(description="FlowState gateway")
    ap.add_argument("--udp-port", type=int, default=4210)
    ap.add_argument("--http-port", type=int, default=8080)
    ap.add_argument("--log-dir", default=str(Path(__file__).parent / "logs"),
                    help="folder for the event log CSV ('' = no file)")
    args = ap.parse_args()

    gw = Gateway(Path(args.log_dir) if args.log_dir else None)
    threading.Thread(target=udp_loop, args=(gw, args.udp_port), daemon=True).start()

    server = ThreadingHTTPServer(("0.0.0.0", args.http_port), make_handler(gw))
    print(f"Dashboard: http://localhost:{args.http_port}")
    ips = local_ips()
    if ips:
        print("Gateway IP for secrets.h (pick the Wi-Fi one):", ", ".join(ips))
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped")


if __name__ == "__main__":
    main()
