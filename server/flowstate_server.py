"""FlowState server: runs on the laptop, between the Arduino and the dashboard.

The Arduino and the dashboard talk to it with plain HTTP, in the same way as
they would talk to ThingSpeak:

    POST /update                                   write a new entry (status or command)
    GET  /channels/<id>/feeds/last.json?api_key=   newest entry ("-1" when empty)
    GET  /channels/<id>/fields/<n>.json?results=N  last N values of one field (graph)
    GET  /                                         the dashboard (hmi/dashboard.*)

Two channels:
    channel 1            "status"   - the Arduino writes, the dashboard reads
    COMMAND_CHANNEL_ID   "commands" - the dashboard writes, the Arduino reads

The keys of the Arduino are read from main/secrets.h, so the server and the
Arduino always use the same keys. The dashboard gets its own keys, made new
every time the server starts.

Every status and every command is saved with a time stamp in
server/logs/ (one CSV file per day), so events can be looked up later.

Start:
    python server/flowstate_server.py            # normal use, with the Arduino
    python server/flowstate_server.py --test     # test keys, for tools/simulator.py
Then open the address it prints in a browser.
"""
import argparse
import csv
import json
import re
import secrets
import socket
import threading
import time
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

ROOT = Path(__file__).resolve().parent.parent
HMI_DIR = ROOT / "hmi"
SECRETS_FILE = ROOT / "main" / "secrets.h"
LOG_DIR = Path(__file__).resolve().parent / "logs"

STATUS_CHANNEL = "1"
KEEP_ENTRIES = 20000        # entries kept in memory per channel (5.5 hours at 1 per second)
MIN_GAP_S = 0.2             # refuse writes that come faster than this (per channel)

CHANNELS = {}               # channel id -> {"name", "write", "read", "entries", "last_write"}
LOCK = threading.Lock()
DASHBOARD_KEYS = {}


# ------------------------------------------------------------------ set up

def read_secrets(path):
    """Read the #define values from main/secrets.h."""
    text = path.read_text(encoding="utf-8")
    values = dict(re.findall(r'#define\s+(\w+)\s+"([^"]*)"', text))
    for name in ("STATUS_WRITE_KEY", "COMMAND_CHANNEL_ID", "COMMAND_READ_KEY"):
        if not values.get(name):
            raise SystemExit(f"{name} is missing in {path}")
    return values


def make_channels(arduino):
    """arduino = the keys the Arduino uses (from secrets.h or the test keys)."""
    DASHBOARD_KEYS["status_read"] = secrets.token_hex(8).upper()
    DASHBOARD_KEYS["command_write"] = secrets.token_hex(8).upper()
    CHANNELS.clear()
    CHANNELS[STATUS_CHANNEL] = {
        "name": "status", "write": arduino["STATUS_WRITE_KEY"],
        "read": DASHBOARD_KEYS["status_read"], "entries": [], "last_write": 0.0}
    CHANNELS[arduino["COMMAND_CHANNEL_ID"]] = {
        "name": "commands", "write": DASHBOARD_KEYS["command_write"],
        "read": arduino["COMMAND_READ_KEY"], "entries": [], "last_write": 0.0}


def my_addresses():
    """The IPv4 addresses of this laptop (to put in SERVER_HOST)."""
    found = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            found.add(info[4][0])
    except OSError:
        pass
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))          # no data is sent
        found.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    return sorted(a for a in found if not a.startswith(("127.", "169.254.")))


# ------------------------------------------------------------------ logging

def log_entry(channel_name, entry):
    """Save one entry in server/logs/<channel>_<date>.csv"""
    LOG_DIR.mkdir(exist_ok=True)
    path = LOG_DIR / f"{channel_name}_{datetime.now():%Y%m%d}.csv"
    new_file = not path.exists()
    with path.open("a", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        if new_file:
            writer.writerow(["time", "entry_id"] + [f"field{i}" for i in range(1, 9)] + ["status"])
        writer.writerow([datetime.now().isoformat(timespec="milliseconds"), entry["entry_id"]]
                        + [entry.get(f"field{i}") or "" for i in range(1, 9)]
                        + [entry.get("status", "")])


# ------------------------------------------------------------------ dashboard

def dashboard_page():
    html = (HMI_DIR / "dashboard.html").read_text(encoding="utf-8")
    css = (HMI_DIR / "dashboard.css").read_text(encoding="utf-8")
    js = (HMI_DIR / "dashboard.js").read_text(encoding="utf-8")
    config = {"baseUrl": "", "statusChannelId": STATUS_CHANNEL,
              "statusReadKey": DASHBOARD_KEYS["status_read"],
              "commandWriteKey": DASHBOARD_KEYS["command_write"],
              "updateSeconds": 1}
    js = "window.FLOWSTATE_CONFIG = " + json.dumps(config) + ";\n" + js
    return html.replace("%%PLUGIN_CSS%%", css).replace("%%PLUGIN_JAVASCRIPT%%", js)


# ------------------------------------------------------------------ HTTP

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass                                        # keep the window quiet

    def send(self, code, text, ctype="text/plain"):
        data = text.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")    # the Arduino reads until the server closes
        self.end_headers()
        self.wfile.write(data)
        self.close_connection = True

    def write_entry(self, params):
        key = params.get("api_key", "")
        cid = next((c for c, ch in CHANNELS.items() if ch["write"] == key), None)
        if cid is None:
            return self.send(200, "0")              # wrong key: like ThingSpeak, answer 0
        ch = CHANNELS[cid]
        with LOCK:
            now = time.time()
            if now - ch["last_write"] < MIN_GAP_S:
                return self.send(200, "0")          # too fast
            ch["last_write"] = now
            last_id = ch["entries"][-1]["entry_id"] if ch["entries"] else 0
            entry = {"created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                     "entry_id": last_id + 1}
            for i in range(1, 9):
                entry[f"field{i}"] = params.get(f"field{i}")
            if "status" in params:
                entry["status"] = params["status"]
            ch["entries"].append(entry)
            del ch["entries"][:-KEEP_ENTRIES]
        log_entry(ch["name"], entry)
        if ch["name"] == "commands":
            print(f"{datetime.now():%H:%M:%S}  command #{entry['entry_id']}: field1={entry['field1']}")
        return self.send(200, str(entry["entry_id"]))

    def do_GET(self):
        url = urlparse(self.path)
        params = {k: v[0] for k, v in parse_qs(url.query).items()}
        parts = url.path.strip("/").split("/")

        if url.path in ("/", "/index.html", "/preview"):
            return self.send(200, dashboard_page(), "text/html; charset=utf-8")
        if url.path == "/update":
            return self.write_entry(params)
        if len(parts) >= 3 and parts[0] == "channels" and parts[1] in CHANNELS:
            ch = CHANNELS[parts[1]]
            if params.get("api_key") != ch["read"]:
                return self.send(400, '{"status":"400","error":"wrong read key"}', "application/json")
            with LOCK:
                entries = list(ch["entries"])
            if parts[2:] == ["feeds", "last.json"]:
                if not entries:
                    return self.send(404, "-1", "application/json")   # empty, like ThingSpeak
                # compact JSON like ThingSpeak: "field1":"6" (the Arduino reads it with strstr)
                return self.send(200, json.dumps(entries[-1], separators=(",", ":")), "application/json")
            if parts[2] == "fields" and len(parts) == 4:
                n = int(params.get("results", "100"))
                field = "field" + parts[3].split(".")[0]
                feeds = [{"created_at": e["created_at"], "entry_id": e["entry_id"], field: e.get(field)}
                         for e in entries[-n:]]
                return self.send(200, json.dumps({"channel": {"id": parts[1]}, "feeds": feeds}),
                                 "application/json")
        return self.send(404, "not found")

    def do_POST(self):
        if urlparse(self.path).path != "/update":
            return self.send(404, "not found")
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8")
        params = {k: v[0] for k, v in parse_qs(body).items()}
        return self.write_entry(params)

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Content-Length", "0")
        self.end_headers()


# ------------------------------------------------------------------ start

def main():
    ap = argparse.ArgumentParser(description="FlowState server (laptop)")
    ap.add_argument("--port", type=int, default=9100)
    ap.add_argument("--test", action="store_true",
                    help="use the test keys of tools/simulator.py instead of main/secrets.h")
    args = ap.parse_args()

    if args.test:
        arduino = {"STATUS_WRITE_KEY": "STATUSWRITE", "COMMAND_CHANNEL_ID": "1002",
                   "COMMAND_READ_KEY": "CMDREAD"}
        print("TEST MODE: keys of tools/simulator.py")
    else:
        if not SECRETS_FILE.exists():
            raise SystemExit("main/secrets.h not found: copy main/secrets.example.h and fill it in")
        arduino = read_secrets(SECRETS_FILE)
    make_channels(arduino)

    server = ThreadingHTTPServer(("0.0.0.0", args.port), Handler)
    print("FlowState server is running. Stop with Ctrl+C.")
    print("Dashboard on this laptop : http://127.0.0.1:%d" % args.port)
    for address in my_addresses():
        print("Address for SERVER_HOST  : %s   (dashboard: http://%s:%d)" % (address, address, args.port))
    print("Log files                : %s" % LOG_DIR)
    server.serve_forever()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped")
