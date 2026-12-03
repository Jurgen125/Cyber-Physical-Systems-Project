# FlowState - Cyber-Physical Systems project

Wireless tank monitoring with pump control on an Arduino MKR WiFi 1010.
An HC-SR04 measures the water level every 100 ms, a state machine decides
what the pump does, and the status goes to ThingSpeak over Wi-Fi every 1 s
(paid ThingSpeak license). ThingSpeak is the web server; the Arduino does the
HTTP POST and GET requests itself. The HMI is a ThingSpeak Plugin.

```
main/      Arduino firmware (C, one .ino for setup/loop and WiFiNINA)
hmi/       ThingSpeak Plugin: plugin.html, plugin.css, plugin.js
tools/     test tools for the laptop (fake ThingSpeak + fake Arduino)
INTERFACE.md   ThingSpeak channels, fields and commands
REGISTERS.md   all registers used (GPIO, TC3, TC4, EIC, sleep)
```

## Firmware files

| File | What it does |
|---|---|
| `main.ino` | `setup()`, `loop()`, WiFiNINA wrappers, serial test commands |
| `config.h` | all pins, thresholds and timing |
| `secrets.example.h` | template for Wi-Fi and ThingSpeak keys |
| `gpio.c` | pins via PORT registers |
| `timer.c` | TC3 100 ms interrupt, TC4 stopwatch |
| `sensor.c` | HC-SR04 trigger + echo via EIC interrupt |
| `filter.c` | median of 5, then average of 4 |
| `statemachine.c` | STARTUP / NORMAL / WARNING / CRITICAL / FAULT |
| `pump.c` | H-bridge with 4 MOSFETs, safe switching |
| `buzzer.c` | alarm beep |
| `cycle.c` | the 100 ms cycle (runs in the TC3 interrupt) |
| `thingspeak.c` | HTTP POST status, HTTP GET commands |
| `power.c` | peripherals off, sleep between interrupts |

## Setup

### 1. ThingSpeak channels

Make two channels on thingspeak.com:

1. **FlowState status** with 8 fields: Level cm, Level %, Pump, Control,
   State, Alarm, Last command, Command result (see INTERFACE.md).
2. **FlowState commands** with 5 fields: Command, Crit low, Warn low,
   Warn high, Crit high.

Write down: status channel ID + write key + read key, command channel ID +
write key + read key.

### 2. Arduino

1. Copy `main/secrets.example.h` to `main/secrets.h` (this file is in
   `.gitignore`, never commit it) and fill in the Wi-Fi name/password, the
   status write key, the command channel ID and the command read key.
2. Arduino IDE: install the board package "Arduino SAMD Boards" and the
   library "WiFiNINA". Open `main/main.ino`, board "Arduino MKR WiFi 1010".
3. Check `THINGSPEAK_PAID` in `config.h` (1 = paid license, 1 s updates;
   0 = free, 15 s). The sensor height can be set in the HMI; the start value
   is `SENSOR_TO_BOTTOM_MM` in `config.h`.
4. Upload. With `DEBUG_SERIAL = 1` the Serial Monitor (115200) shows the
   status twice per second. Type `HELP` for test commands
   (`SIM 12`, `SIM FAULT`, `REAL`, `FILL`, `DRAIN`, `STOP`, `ACK`,
   `HEIGHT 25`).
5. For the energy measurement set `DEBUG_SERIAL 0` (USB is then detached).

### 3. HMI as ThingSpeak Plugin

1. ThingSpeak -> Apps -> Plugins -> New -> Custom.
2. Paste `hmi/plugin.html` in the HTML pane, `hmi/plugin.css` in the CSS pane
   and `hmi/plugin.js` in the JavaScript pane.
3. At the top of the JavaScript pane fill in the status channel ID, status
   read key and command write key, and `paidLicense` (same as
   `THINGSPEAK_PAID`).
4. Save and add the plugin to the private view of the status channel.

## Hardware notes

- **H-bridge:** IN1 = D3 (P left), IN2 = D4 (N left), IN3 = D7 (P right),
  IN4 = D0 (N right). Pull-downs on the N gates and pull-ups (to the pump
  supply) on the P gates keep all MOSFETs off during reset.
- **P-channel gates:** checked by the team. The code uses `HB_P_ON_LEVEL 1`
  (`1` on the pin = P MOSFET on); set it to `0` if your gate drive is
  inverted.
- **Pump direction wrong?** Set `PUMP_SWAP_DIRECTION 1`.
- **Echo:** the HC-SR04 gives 5 V; a level shifter on D2 brings it to 3.3 V.
- **Security:** plain HTTP is used (faster, less energy), so the API keys go
  over the network unencrypted. Accepted for this project; use port 443
  (HTTPS) in a real installation.

## Testing without hardware

```
python tools/fake_thingspeak.py --min-gap 1
python tools/simulator.py --upload 1 --poll 1
```

Open http://127.0.0.1:9100/preview to see the HMI with the fake Arduino.
`simulator.py` can also run against the real ThingSpeak with your own keys
(see the top of the file).
