# FlowState - interface between Arduino, server and dashboard

The web server runs on the laptop (`server/flowstate_server.py`, port 9100).
The Arduino does the HTTP requests itself (POST and GET) over Wi-Fi with
plain HTTP to `SERVER_HOST:SERVER_PORT` (secrets.h). The dashboard is served
by the same server and uses the same requests.

The requests have the same form as ThingSpeak's API, so the Arduino could
also talk to api.thingspeak.com (then max 1 update per 15 s with a free
license). The laptop server has no such limit: everything runs every 1 s.

```
Arduino   --HTTP POST /update (every 1 s)--------------> channel 1 "status"
Arduino   <-HTTP GET  /channels/ID/feeds/last.json (1 s)- command channel (ID = COMMAND_CHANNEL_ID)
Dashboard --HTTP GET  status (every 1 s)---------------> channel 1
Dashboard --HTTP POST /update (button)-----------------> command channel
```

## Channel 1 - status (written by the Arduino)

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

The dashboard reads the current sensor height from the `sensor 25.0 cm` part of
the status text (all 8 fields are in use).

Request (body is `application/x-www-form-urlencoded`):

```
POST /update HTTP/1.0
Host: <SERVER_HOST>
Content-Type: application/x-www-form-urlencoded
Content-Length: ...
Connection: close

api_key=<status write key>&field1=12.4&field2=62&field3=0&...&status=...
```

The server answers with the new entry number, or `0` when the write is
refused (wrong key, or more than 5 writes per second on one channel).

## Command channel (written by the dashboard)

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
executed. An empty channel returns status 404 with body `-1`.

The Arduino reports the result in field7/field8 of its next status upload,
so the dashboard can show "Fill: ok" or "rejected".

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
`SENSOR_TO_BOTTOM_MM` from config.h again; set it again in the dashboard or change
the default in config.h.

## Timing

| What | Period |
|---|---|
| measure + control + act | 100 ms (TC3 interrupt) |
| status upload (Arduino -> server) | 1 s |
| command read (Arduino <- server) | 1 s |
| dashboard status read | 1 s |
| dashboard graph read | 5 s |
| dashboard command | max 1 per 1 s |
| "connection lost" in the dashboard | after 3 s without a new status |

## Server keys and logs

- The Arduino keys (`STATUS_WRITE_KEY`, `COMMAND_CHANNEL_ID`,
  `COMMAND_READ_KEY`) are read by the server from `main/secrets.h`.
- The dashboard gets a new read key (status) and write key (commands) every
  time the server starts; they are put into the page by the server.
- Every entry is saved in `server/logs/status_<date>.csv` and
  `server/logs/commands_<date>.csv`. The server keeps the last 20000
  entries per channel in memory (about 5.5 hours).

Note: one HTTP request takes about 0.2-0.5 s, so with 1 s uploads and 1 s
command reads the Wi-Fi is busy most of the time. The tank control does not
wait for this (it runs in the 100 ms interrupt).
