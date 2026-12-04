# FlowState - Cyber-Physical Systems project

Wireless tank monitoring with pump control on an Arduino MKR WiFi 1010.
An HC-SR04 measures the water level every 100 ms, a state machine decides
what the pump does, and every 1 s the Arduino sends its status to a small
web server on the laptop and reads the newest command (HTTP POST and GET).
The laptop server also shows the dashboard in the browser.

```
Arduino --HTTP POST status (1 s)--> laptop: server/flowstate_server.py <-- browser (dashboard, 1 s)
Arduino <-HTTP GET command (1 s)---
```

```
main/      Arduino firmware (C, one .ino for setup/loop and WiFiNINA)
server/    the web server for the laptop (Python, no extra packages)
hmi/       the dashboard: dashboard.html, dashboard.css, dashboard.js
tools/     simulator.py: a fake Arduino for tests without hardware
INTERFACE.md   HTTP requests, fields and commands
REGISTERS.md   all registers used (GPIO, TC3, TC4, EIC, sleep)
```

## Firmware files

| File | What it does |
|---|---|
| `main.ino` | `setup()`, `loop()`, WiFiNINA wrappers, serial test commands |
| `config.h` | all pins, thresholds and timing |
| `secrets.example.h` | template for Wi-Fi, server address and keys |
| `gpio.c` | pins via PORT registers |
| `timer.c` | TC3 100 ms interrupt, TC4 stopwatch |
| `sensor.c` | HC-SR04 trigger + echo via EIC interrupt |
| `filter.c` | median of 5, then average of 4 |
| `statemachine.c` | STARTUP / NORMAL / WARNING / CRITICAL / FAULT |
| `pump.c` | H-bridge with 4 MOSFETs, safe switching |
| `cycle.c` | the 100 ms cycle (runs in the TC3 interrupt) |
| `comms.c` | HTTP POST status, HTTP GET commands (to the laptop server) |
| `power.c` | peripherals off, sleep between interrupts |

## Setup

### 1. Network

The Arduino and the laptop must be on the **same 2.4 GHz Wi-Fi network**.
School networks (eduroam, or networks that block devices from talking to
each other) do not work. A phone hotspot works:

- iPhone: Settings -> Personal Hotspot -> turn on "Maximize Compatibility".
- Android: Hotspot -> AP band -> 2.4 GHz.

Connect the laptop to the hotspot too. Traffic between the Arduino and the
laptop stays inside the hotspot and uses no mobile data.

### 2. Start the server on the laptop

```
python server/flowstate_server.py
```

It prints the laptop address, for example
`Address for SERVER_HOST : 172.20.10.2`. The first time Windows asks if
Python may accept connections: click **Allow**.

### 3. Arduino

1. Copy `main/secrets.example.h` to `main/secrets.h` (this file is in
   `.gitignore`, never commit it) and fill in:
   - `WIFI_SSID` / `WIFI_PASS`: the hotspot;
   - `SERVER_HOST`: the address the server printed;
   - the three keys: make up any letters and digits. The server reads them
     from the same file.
2. Arduino IDE: install the board package "Arduino SAMD Boards" and the
   library "WiFiNINA". Open `main/main.ino`, board "Arduino MKR WiFi 1010".
3. Upload. With `DEBUG_SERIAL = 1` the Serial Monitor (115200) shows the
   status twice per second and the last answer of the server. Type `HELP` for
   test commands (`SIM 12`, `SIM FAULT`, `REAL`, `FILL`, `DRAIN`, `STOP`,
   `ACK`, `HEIGHT 25`).
4. For the energy measurement set `DEBUG_SERIAL 0` (USB is then detached).

If the laptop gets another address (other network), change `SERVER_HOST`
and upload again.

### 4. Dashboard

Open `http://127.0.0.1:9100` on the laptop, or the address the server
printed on another device in the same network. Set the sensor height
(distance from the sensor to the tank floor) in the "Sensor height" card.

### 5. Logs

Every status and every command is saved with a time stamp in
`server/logs/status_<date>.csv` and `server/logs/commands_<date>.csv`.

## Hardware notes

- **H-bridge:** IN1 = D6 (P left), IN2 = D7 (N left), IN3 = D10 (P right),
  IN4 = D9 (N right). The on-board LED (D6) lights up when IN1 is on. High side: 2 P-channel MOSFETs, each switched by its
  own N-channel driver MOSFET that pulls the P gate down. Low side: 2
  N-channel MOSFETs. So every pin drives a logic-level N-channel gate (on at
  3.3 V): pin HIGH = MOSFET on, LOW = off.
- **Pull resistors:** pull-downs on the 4 N gates the pins drive and pull-ups
  (to the pump supply) on the 2 P gates keep all MOSFETs off during reset.
- **Pump direction wrong?** Set `PUMP_SWAP_DIRECTION 1`.
- **Echo:** the HC-SR04 gives 5 V; a level shifter on D2 brings it to 3.3 V.
- **Security:** plain HTTP inside the local network, keys are not encrypted
  and anyone in the same network can open the dashboard. Accepted for this
  prototype.

## Testing without hardware

```
python server/flowstate_server.py --test
python tools/simulator.py
```

Open http://127.0.0.1:9100 to see the dashboard with the fake Arduino.
