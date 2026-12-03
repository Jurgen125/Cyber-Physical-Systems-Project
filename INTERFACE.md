# FlowState - ThingSpeak interface

ThingSpeak is the web server. The Arduino does the HTTP requests itself
(POST and GET) over Wi-Fi with plain HTTP (`api.thingspeak.com`, port 80).
The HMI is a ThingSpeak Plugin that uses the same two channels.

We use a paid ThingSpeak license: 1 update per second per channel. That is
the fastest ThingSpeak allows (also paid), so the status reaches the HMI
every 1 s, not every 100 ms. With a free account set `THINGSPEAK_PAID 0`
(config.h) and `paidLicense: false` (plugin.js): then everything runs at
15 s / 3 s.

```
Arduino --HTTP POST /update (every 1 s)--------------> channel 1 "FlowState status"
Arduino <-HTTP GET  /channels/ID/feeds/last.json (1 s)- channel 2 "FlowState commands"
HMI     --HTTP GET  status (every 1 s)---------------> channel 1
HMI     --HTTP POST /update (button)-----------------> channel 2
```

## Channel 1 - "FlowState status" (written by the Arduino)

| Field | Name | Values |
|---|---|---|
| field1 | Level (cm) | e.g. `12.4` |
| field2 | Level (%) | 0-100 (`LEVEL_FULL_MM` = 100 %) |
| field3 | Pump | 0 stopped, 1 filling, 2 draining |
| field4 | Control | 0 operator (manual), 1 system (automatic), 2 nobody (safe off) |
| field5 | State | 0 STARTUP, 1 NORMAL, 2 WARNING, 3 CRITICAL, 4 FAULT |
| field6 | Alarm | 0 none, 1 active, 2 acknowledged |
| field7 | Last command | entry_id of the last command the Arduino handled |
| field8 | Command result | 0 ok, 1 wrong state, 2 no alarm, 3 bad thresholds, 4 unknown, 5 bad sensor height |
| status | Text | e.g. `NORMAL \| operator controls pump \| pump stopped \| alarm off \| sensor 25.0 cm \| cmd 3 ok` |

The HMI reads the current sensor height from the `sensor 25.0 cm` part of
the status text (all 8 fields are in use).

Request (body is `application/x-www-form-urlencoded`):

```
POST /update HTTP/1.0
Host: api.thingspeak.com
Content-Type: application/x-www-form-urlencoded
Content-Length: ...
Connection: close

api_key=<status write key>&field1=12.4&field2=62&field3=0&...&status=...
```

ThingSpeak answers with the new entry number, or `0` when the write is
refused (too fast: max 1 write per 1 s paid / 15 s free, per channel).

## Channel 2 - "FlowState commands" (written by the HMI)

| Field | Meaning |
|---|---|
| field1 | command: 1 FILL, 2 DRAIN, 3 STOP, 4 ACK alarm, 5 THRESHOLDS, 6 SENSOR HEIGHT |
| field2-5 | only for 5: critical low, warning low, warning high, critical high (mm) |
| field2 | only for 6: sensor height = sensor face to tank floor (mm), 100-1000 |

The `entry_id` of the entry is the command number. The Arduino reads

```
GET /channels/<id>/feeds/last.json?api_key=<command read key> HTTP/1.0
```

every 1 s. It only executes an entry with a higher `entry_id` than the last
one. The first read after a restart is skipped, so an old command is never
executed. An empty channel returns `-1`.

The Arduino reports the result in field7/field8 of its next status upload,
so the HMI can show "Fill: ok" or "rejected".

## Rules in the Arduino (statemachine.c)

| State | Pump | Operator commands |
|---|---|---|
| any state | - | THRESHOLDS and SENSOR HEIGHT are always allowed |
| STARTUP | off | pump commands rejected (wrong state) |
| NORMAL / WARNING | operator chooses | FILL, DRAIN, STOP, THRESHOLDS |
| CRITICAL high | system drains | only ACK |
| CRITICAL low | system fills | only ACK |
| FAULT | off | only ACK |

CRITICAL goes back to NORMAL when the level is inside the safe band
(warning low + 5 mm ... warning high - 5 mm) and the alarm is acknowledged.
FAULT is left after 3 good readings.

The sensor height is kept in RAM. After a restart the Arduino starts with
`SENSOR_TO_BOTTOM_MM` from config.h again; set it again in the HMI or change
the default in config.h.

## Timing

| What | Paid (default) | Free | Limited by |
|---|---|---|---|
| measure + control + act | 100 ms | 100 ms | TC3 interrupt |
| status upload | 1 s | 15 s | ThingSpeak license |
| command read | 1 s | 3 s | choice |
| HMI status read | 1 s | 5 s | choice |
| HMI command | max 1 per 1 s | max 1 per 15 s | ThingSpeak license |
| "connection lost" in HMI | 3 s | 45 s | 3 missed uploads |

Note: one HTTP request takes about 0.2-0.5 s, so with 1 s uploads and 1 s
command reads the Wi-Fi is busy most of the time. The tank control does not
wait for this (it runs in the 100 ms interrupt).
