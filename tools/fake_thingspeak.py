"""Fake ThingSpeak server for testing on a laptop (no internet, no keys needed).

It understands the same HTTP calls as the real api.thingspeak.com that
FlowState uses:
    POST or GET /update                         (write, max 1 per --min-gap s per channel)
    GET /channels/<id>/feeds/last.json          (newest entry, "-1" when empty)
    GET /channels/<id>/fields/1.json?results=N  (for the graph)
and it serves the HMI plugin exactly as ThingSpeak would show it:
    http://127.0.0.1:9100/preview

Test channels and keys (use these in simulator.py, they are not real keys):
    status channel  1001  write STATUSWRITE   read STATUSREAD
    command channel 1002  write CMDWRITE      read CMDREAD

    python tools/fake_thingspeak.py              # 15 s limit like the free license
    python tools/fake_thingspeak.py --min-gap 2  # faster for quick tests
"""
import argparse
import json
import threading
import time
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

HMI_DIR = Path(__file__).resolve().parent.parent / "hmi"

CHANNELS = {
    "1001": {"write": "STATUSWRITE", "read": "STATUSREAD", "entries": [], "last_write": 0.0},
    "1002": {"write": "CMDWRITE", "read": "CMDREAD", "entries": [], "last_write": 0.0},
}
LOCK = threading.Lock()
MIN_GAP = 15.0


def channel_for_write_key(key):
    for cid, ch in CHANNELS.items():
        if ch["write"] == key:
            return cid, ch
    return None, None


def build_preview(port):
    html = (HMI_DIR / "plugin.html").read_text(encoding="utf-8")
    css = (HMI_DIR / "plugin.css").read_text(encoding="utf-8")
    js = (HMI_DIR / "plugin.js").read_text(encoding="utf-8")
    test = ("window.FLOWSTATE_TEST = {baseUrl: 'http://127.0.0.1:%d', statusChannelId: '1001', "
            "statusReadKey: 'STATUSREAD', commandWriteKey: 'CMDWRITE', paidLicense: %s};\n"
            % (port, "true" if MIN_GAP <= 1 else "false"))
    return html.replace("%%PLUGIN_CSS%%", css).replace("%%PLUGIN_JAVASCRIPT%%", test + js)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def send(self, code, text, ctype="text/plain"):
        data = text.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def do_update(self, params):
        key = params.get("api_key", "")
        cid, ch = channel_for_write_key(key)
        if ch is None:
            return self.send(200, "0")                     # ThingSpeak: wrong key -> 0
        with LOCK:
            now = time.time()
            if now - ch["last_write"] < MIN_GAP:
                print(f"  channel {cid}: write REFUSED (too fast)")
                return self.send(200, "0")
            ch["last_write"] = now
            entry = {"created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                     "entry_id": len(ch["entries"]) + 1}
            for i in range(1, 9):
                entry[f"field{i}"] = params.get(f"field{i}")
            if "status" in params:
                entry["status"] = params["status"]
            ch["entries"].append(entry)
        shown = {k: v for k, v in entry.items() if v is not None and k != "created_at"}
        print(f"  channel {cid}: new entry {json.dumps(shown)}")
        return self.send(200, str(entry["entry_id"]))

    def do_GET(self):
        url = urlparse(self.path)
        params = {k: v[0] for k, v in parse_qs(url.query).items()}
        parts = url.path.strip("/").split("/")

        if url.path == "/preview":
            return self.send(200, build_preview(self.server.server_port), "text/html; charset=utf-8")
        if url.path == "/update":
            return self.do_update(params)
        if len(parts) >= 3 and parts[0] == "channels" and parts[1] in CHANNELS:
            ch = CHANNELS[parts[1]]
            if params.get("api_key") != ch["read"]:
                return self.send(400, '{"status":"400","error":"wrong read key"}', "application/json")
            with LOCK:
                entries = list(ch["entries"])
            if parts[2:] == ["feeds", "last.json"]:
                if not entries:
                    return self.send(200, "-1", "application/json")
                return self.send(200, json.dumps(entries[-1]), "application/json")
            if parts[2] == "fields" and len(parts) == 4:
                n = int(params.get("results", "100"))
                field = "field" + parts[3].split(".")[0]
                feeds = [{"created_at": e["created_at"], "entry_id": e["entry_id"], field: e.get(field)}
                         for e in entries[-n:]]
                return self.send(200, json.dumps({"channel": {"id": parts[1]}, "feeds": feeds}), "application/json")
        return self.send(404, "not found")

    def do_POST(self):
        if urlparse(self.path).path != "/update":
            return self.send(404, "not found")
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8")
        params = {k: v[0] for k, v in parse_qs(body).items()}
        return self.do_update(params)

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()


def main():
    global MIN_GAP
    ap = argparse.ArgumentParser(description="Fake ThingSpeak for FlowState tests")
    ap.add_argument("--port", type=int, default=9100)
    ap.add_argument("--min-gap", type=float, default=15.0, help="seconds between writes per channel")
    args = ap.parse_args()
    MIN_GAP = args.min_gap
    print(f"Fake ThingSpeak on http://127.0.0.1:{args.port}  (HMI: http://127.0.0.1:{args.port}/preview)")
    print(f"Write limit: 1 per {MIN_GAP:g} s per channel")
    ThreadingHTTPServer(("127.0.0.1", args.port), Handler).serve_forever()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
