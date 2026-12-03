# FlowState - ThingSpeak interface

The Arduino talks directly to ThingSpeak over Wi-Fi with plain HTTP
(`api.thingspeak.com`, port 80). The HMI is a ThingSpeak Plugin that uses
the same two channels.

```
Arduino --HTTP POST /update (every 15 s)-------------> channel 1 "FlowState status"
Arduino <-HTTP GET  /channels/ID/feeds/last.json (3 s)- channel 2 "FlowState commands"
HMI     --HTTP GET  status (every 5 s)---------------> channel 1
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
| field8 | Command result | 0 ok, 1 wrong state, 2 no alarm, 3 bad thresholds, 4 unknown |
| status | Text | e.g. `NORMAL \| pump stopped \| cmd 3 ok` |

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
refused (free license: max 1 write per 15 s per channel).

## Channel 2 - "FlowState commands" (written by the HMI)

| Field | Meaning |
|---|---|
| field1 | command: 1 FILL, 2 DRAIN, 3 STOP, 4 ACK alarm, 5 THRESHOLDS |
| field2-5 | only for 5: critical low, warning low, warning high, critical high (mm) |

The `entry_id` of the entry is the command number. The Arduino reads

```
GET /channels/<id>/feeds/last.json?api_key=<command read key> HTTP/1.0
```

every 3 s. It only executes an entry with a higher `entry_id` than the last
one. The first read after a restart is skipped, so an old command is never
executed. An empty channel returns `-1`.

The Arduino reports the result in field7/field8 of its next status upload,
so the HMI can show "Fill: ok" or "rejected".

## Rules in the Arduino (statemachine.c)

| State | Pump | Operator commands |
|---|---|---|
| STARTUP | off | rejected (wrong state) |
| NORMAL / WARNING | operator chooses | FILL, DRAIN, STOP, THRESHOLDS |
| CRITICAL high | system drains | only ACK |
| CRITICAL low | system fills | only ACK |
| FAULT | off | only ACK |

CRITICAL goes back to NORMAL when the level is inside the safe band
(warning low + 5 mm ... warning high - 5 mm) and the alarm is acknowledged.
FAULT is left after 3 good readings.

## Timing

| What | Period | Limited by |
|---|---|---|
| measure + control + act | 100 ms | TC3 interrupt |
| status upload | 15 s | ThingSpeak free license |
| command read | 3 s | choice (reads are not limited) |
| HMI status read | 5 s | choice |
| HMI command | max 1 per 15 s | ThingSpeak free license |
| "connection lost" in HMI | 45 s without new status | 3 missed uploads |
