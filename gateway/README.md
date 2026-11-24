# FlowState gateway + dashboard

Runs on the laptop. Python 3.9+ standard library only (no `pip install`).
Message formats: see [../INTERFACE.md](../INTERFACE.md).

## Run with the real Arduino

1. Copy `main/secrets.example.h` to `main/secrets.h` and fill in the Wi-Fi
   name, password and the laptop's IP address (`ipconfig` → IPv4 of the Wi-Fi
   adapter). Laptop and Arduino must be on the same network.
2. Arduino IDE: install the **WiFiNINA** library, upload `main/main.ino`.
3. Start the gateway:
   ```
   python gateway.py
   ```
4. Open http://localhost:8080
5. Windows may ask to allow Python through the firewall: allow it on
   private networks, otherwise the UDP packets from the Arduino are blocked.

## Test without hardware

Two terminals:
```
python gateway.py
python simulator.py --start-cm 12
```
`simulator.py` is a fake Arduino: same UDP protocol as `main/comms.cpp` and a
copy of the state machine in `main/control.c`. Options:
`--fill 1.5` (hand filling in mm/s), `--fault-at 30` (5 s sensor fault),
`--loss 0.2` (drop 20 % of the packets).

## Files

| File | What |
|---|---|
| `gateway.py` | UDP ↔ Arduino, HTTP API, 15 min history, event log (also written to `logs/*.csv`) |
| `static/` | Dashboard (HTML/CSS/JS, no external libraries, works offline) |
| `simulator.py` | Fake Arduino for testing |
