/*
 * comms.c - talk to the FlowState server with HTTP POST and HTTP GET
 *
 * The server is server/flowstate_server.py on the laptop (SERVER_HOST and
 * SERVER_PORT in secrets.h). It speaks the same HTTP "language" as
 * ThingSpeak, so the Arduino could also talk to api.thingspeak.com.
 *
 * Two channels on the server:
 *
 *  Channel 1 "FlowState status" - the Arduino WRITES (HTTP POST /update):
 *    field1 level (cm)            field5 state (0 STARTUP, 1 NORMAL, 2 WARNING,
 *    field2 level (%)                           3 CRITICAL, 4 FAULT)
 *    field3 pump (0 stop,         field6 alarm (0 none, 1 active, 2 acknowledged)
 *           1 fill, 2 drain)      field7 number of the last command we handled
 *    field4 control (0 operator,  field8 result of that command (0 ok, 1-4 rejected)
 *           1 system, 2 safe off) status: the same in words
 *
 *  Channel 2 "FlowState commands" - the dashboard writes, the Arduino READS
 *  (HTTP GET /channels/ID/feeds/last.json):
 *    field1 command (1 FILL, 2 DRAIN, 3 STOP, 4 ACK, 5 THRESHOLDS,
 *                    6 SENSOR HEIGHT)
 *    field2..field5 new thresholds in mm (crit low, warn low, warn high,
 *                   crit high), only for command 5
 *    field2         sensor height in mm, only for command 6
 *    The entry_id that the server gives every new entry is the command number.
 *
 * Every request is: connect, send, then (in the next cycles) read the answer
 * until the server closes the connection. We use HTTP/1.0 so the answer is
 * simple (no "chunked" parts).
 *
 * Timing: the status goes out every 1 s and commands are read every 1 s.
 * Connecting takes about 0.1-0.2 s and blocks the main loop, but NOT the
 * tank: measuring, the state machine and the pump run in the 100 ms
 * interrupt (cycle.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "network.h"
#include "cycle.h"
#include "statemachine.h"
#include "power.h"
#include "comms.h"

#if __has_include("secrets.h")
 #include "secrets.h"
#else
 #error "Copy main/secrets.example.h to main/secrets.h and fill in your Wi-Fi, server address and keys"
#endif

/* what the connection is busy with */
#define JOB_NONE          0
#define JOB_UPLOAD        1
#define JOB_READ_COMMAND  2

/* ------------------------------------------------------------ variables */
static bool     wifi_module_found = false;
static bool     wifi_connected = false;
static bool     have_server_ip = false;
static uint8_t  server_ip[4];
static uint32_t last_wifi_try = 0;

static int      job = JOB_NONE;
static uint32_t job_start_tick = 0;
static char     request[600];
static char     reply[1200];
static int      reply_length = 0;

static bool     first_upload = true;
static uint32_t last_upload_tick = 0;
static uint32_t last_command_tick = 0;
static int      last_job = JOB_NONE;     /* to take turns when both are due */

static long     last_command_id = -1;   /* -1 = we did not read the channel yet */
static int      last_command_result = RESULT_OK;

/* what happened with the last request, for the serial monitor */
static char     debug_text[100] = "";
static const char *job_name_for_debug = "";

static int      uploads_ok = 0;
static int      uploads_failed = 0;

/* ------------------------------------------------------------ helpers */

/* Add text to a URL-encoded body: letters and digits stay, a space becomes
 * '+', everything else becomes %XX (for example '|' -> %7C). */
static void add_url_encoded(char *body, int body_size, const char *text)
{
  const char *hex = "0123456789ABCDEF";
  int length = strlen(body);
  int i;
  char c;

  for (i = 0; text[i] != '\0'; i++) {
    c = text[i];
    if (length + 4 >= body_size) {
      break;                                  /* body is full */
    }
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.') {
      body[length] = c;
      length++;
    } else if (c == ' ') {
      body[length] = '+';
      length++;
    } else {
      body[length] = '%';
      body[length + 1] = hex[(c >> 4) & 0x0F];
      body[length + 2] = hex[c & 0x0F];
      length = length + 3;
    }
  }
  body[length] = '\0';
}

/* Find "key" in the text and read the number behind it.
 * Works for "entry_id":12 and for "field1":"3" (the quote is skipped). */
static bool read_number_after(const char *text, const char *key, long *number)
{
  const char *place = strstr(text, key);
  char *end;
  long value;

  if (place == NULL) {
    return false;
  }
  place = place + strlen(key);
  while (*place == ' ') {
    place++;                                  /* "field1": "3" -> skip the space */
  }
  if (*place == '"') {
    place++;                                  /* "field1":"3" -> skip the quote */
  }
  value = strtol(place, &end, 10);
  if (end == place) {
    return false;                             /* no number there (null) */
  }
  *number = value;
  return true;
}

/* Status in words, for the "status" field */
static void make_status_text(const tank_status_t *st, char *text, int size)
{
  const char *who;

  if (st->control == CONTROL_MANUAL) {
    who = "operator controls pump";
  } else if (st->control == CONTROL_AUTO) {
    who = "SYSTEM controls pump";
  } else {
    who = "pump off (safe)";
  }

  int height = cycle_get_sensor_height();

  /* the HMI reads the sensor height from "sensor 25.0 cm" */
  snprintf(text, size, "%s | %s | pump %s | alarm %s | sensor %d.%d cm | cmd %ld %s",
           sm_state_name(st->state), who, sm_pump_name(st->pump),
           st->alarm == ALARM_ACTIVE ? "ACTIVE" : (st->alarm == ALARM_ACKED ? "acknowledged" : "off"),
           height / 10, height % 10,
           last_command_id < 0 ? 0L : last_command_id,
           sm_result_text(last_command_result));
}

/* Remember a short description of the last answer (no keys in it) */
static void set_debug(const char *what, const char *text)
{
  int i;
  int length;

  snprintf(debug_text, sizeof(debug_text), "%s: %s", what, text);
  length = strlen(debug_text);
  for (i = 0; i < length; i++) {
    if (debug_text[i] == '\r' || debug_text[i] == '\n') {
      debug_text[i] = ' ';            /* keep it on one line */
    }
  }
}

/* Connect and send the request that is in "request[]" */
static bool send_request(uint32_t tick)
{
  if (net_tcp_open(server_ip, SERVER_PORT) == false) {
    set_debug(job_name_for_debug, "connect failed");
    have_server_ip = false;                   /* maybe the IP changed: look it up again */
    return false;
  }
  net_tcp_send(request, strlen(request));
  reply_length = 0;
  reply[0] = '\0';
  job_start_tick = tick;
  return true;
}

/* ------------------------------------------------- job 1: send status */

static void start_upload(uint32_t tick)
{
  tank_status_t st;
  char status_text[200];
  char body[500];

  cycle_get_status(&st);
  make_status_text(&st, status_text, sizeof(status_text));

  snprintf(body, sizeof(body),
           "api_key=%s&field1=%d.%d&field2=%d&field3=%d&field4=%d&field5=%d&field6=%d&field7=%ld&field8=%d&status=",
           STATUS_WRITE_KEY,
           st.level_mm / 10, st.level_mm % 10,     /* mm -> cm with 1 decimal */
           st.level_percent, st.pump, st.control, st.state, st.alarm,
           last_command_id < 0 ? 0L : last_command_id, last_command_result);
  add_url_encoded(body, sizeof(body), status_text);

  snprintf(request, sizeof(request),
           "POST /update HTTP/1.0\r\n"
           "Host: " SERVER_HOST "\r\n"
           "Content-Type: application/x-www-form-urlencoded\r\n"
           "Content-Length: %d\r\n"
           "Connection: close\r\n"
           "\r\n"
           "%s",
           (int)strlen(body), body);

  first_upload = false;
  last_upload_tick = tick;
  job_name_for_debug = "POST status";

  if (send_request(tick)) {
    job = JOB_UPLOAD;
  } else {
    uploads_failed++;
    last_upload_tick = tick - UPLOAD_PERIOD_TICKS + 30;   /* try again in 3 s */
  }
}

static void finish_upload(const char *body)
{
  /* The server answers with the number of the new entry, or 0 if it
   * refused the update (too fast for the license, or a wrong key) */
  if (atol(body) > 0) {
    uploads_ok++;
  } else {
    uploads_failed++;
  }
}

/* -------------------------------------------- job 2: read the command */

static void start_command_read(uint32_t tick)
{
  snprintf(request, sizeof(request),
           "GET /channels/%s/feeds/last.json?api_key=%s HTTP/1.0\r\n"
           "Host: " SERVER_HOST "\r\n"
           "Connection: close\r\n"
           "\r\n",
           COMMAND_CHANNEL_ID, COMMAND_READ_KEY);

  last_command_tick = tick;
  job_name_for_debug = "GET command";
  if (send_request(tick)) {
    job = JOB_READ_COMMAND;
  }
}

static void finish_command_read(const char *body)
{
  long id = 0;
  long command = 0;
  long t1 = 0, t2 = 0, t3 = 0, t4 = 0;

  if (read_number_after(body, "\"entry_id\":", &id) == false) {
    /* The channel is empty (the server answers -1), also right after a
     * server restart: there are no old commands, so the next one (#1) is new. */
    if (strncmp(body, "-1", 2) == 0) {
      last_command_id = 0;
    }
    return;
  }

  /* First read after a restart: this command is old, do NOT execute it */
  if (last_command_id < 0) {
    last_command_id = id;
    return;
  }

  /* A lower number means the server was restarted and counts from 1 again:
   * take over its number, but do not execute this (old) command. */
  if (id < last_command_id) {
    last_command_id = id;
    return;
  }

  /* nothing new */
  if (id == last_command_id) {
    return;
  }
  last_command_id = id;

  if (read_number_after(body, "\"field1\":", &command) == false) {
    last_command_result = RESULT_UNKNOWN_COMMAND;
    return;
  }

  /* execute the command (the state machine decides if it is allowed) */
  if (command == CMD_FILL) {
    last_command_result = cycle_command_pump(PUMP_FILL);
  } else if (command == CMD_DRAIN) {
    last_command_result = cycle_command_pump(PUMP_DRAIN);
  } else if (command == CMD_STOP) {
    last_command_result = cycle_command_pump(PUMP_STOP);
  } else if (command == CMD_ACK) {
    last_command_result = cycle_command_ack();
  } else if (command == CMD_THRESHOLDS) {
    if (read_number_after(body, "\"field2\":", &t1) && read_number_after(body, "\"field3\":", &t2) &&
        read_number_after(body, "\"field4\":", &t3) && read_number_after(body, "\"field5\":", &t4)) {
      last_command_result = cycle_command_thresholds((int)t1, (int)t2, (int)t3, (int)t4);
    } else {
      last_command_result = RESULT_BAD_THRESHOLDS;
    }
  } else if (command == CMD_SENSOR_HEIGHT) {
    if (read_number_after(body, "\"field2\":", &t1)) {
      last_command_result = cycle_command_sensor_height((int)t1);
    } else {
      last_command_result = RESULT_BAD_HEIGHT;
    }
  } else {
    last_command_result = RESULT_UNKNOWN_COMMAND;
  }
}

/* --------------------------------------- read the answer, a bit per cycle */

static void continue_job(uint32_t tick)
{
  int count;
  const char *body;

  /* read what has arrived */
  count = net_tcp_receive(reply + reply_length, (int)sizeof(reply) - 1 - reply_length);
  if (count > 0) {
    reply_length = reply_length + count;
    reply[reply_length] = '\0';
  }

  /* still waiting? */
  if (net_tcp_is_open() && reply_length < (int)sizeof(reply) - 1) {
    if (tick - job_start_tick > HTTP_TIMEOUT_TICKS) {
      set_debug(job_name_for_debug, "timeout");
      net_tcp_close();                      /* no answer: give up */
      if (job == JOB_UPLOAD) {
        uploads_failed++;
      }
      job = JOB_NONE;
    }
    return;
  }

  /* the server closed the connection: the answer is complete */
  net_tcp_close();
  body = strstr(reply, "\r\n\r\n");         /* the body starts after the empty line */

  /* debug: first line of the answer + start of the body */
  {
    char line[90];
    snprintf(line, sizeof(line), "%.30s | %.50s", reply, body != NULL ? body + 4 : "(no body)");
    set_debug(job_name_for_debug, line);
  }

  if (job == JOB_READ_COMMAND && body != NULL && strstr(reply, " 404 ") != NULL &&
      strncmp(body + 4, "-1", 2) == 0) {
    /* empty command channel: the answer is "404" with body "-1" */
    finish_command_read(body + 4);
  } else if (body == NULL || strstr(reply, " 200 ") == NULL) {
    if (job == JOB_UPLOAD) {
      uploads_failed++;
    }
  } else {
    body = body + 4;
    if (job == JOB_UPLOAD) {
      finish_upload(body);
    } else {
      finish_command_read(body);
    }
  }
  job = JOB_NONE;
}

/* ----------------------------------------------------- Wi-Fi connection */

static void check_wifi(uint32_t tick)
{
  bool connected_now = net_wifi_is_connected();

  if (connected_now && wifi_connected == false) {
    /* just connected */
    wifi_connected = true;
    net_wifi_low_power();
    have_server_ip = net_find_ip(SERVER_HOST, server_ip);
    last_wifi_try = tick;
  } else if (connected_now == false) {
    /* no Wi-Fi: stop what we were doing and try again every 10 s */
    wifi_connected = false;
    if (job != JOB_NONE) {
      net_tcp_close();
      job = JOB_NONE;
    }
    if (tick - last_wifi_try >= WIFI_RETRY_TICKS) {
      net_wifi_start(WIFI_SSID, WIFI_PASS);
      last_wifi_try = tick;
    }
  }

  /* connected, but we do not know the IP of the server yet */
  if (wifi_connected && have_server_ip == false && tick - last_wifi_try >= WIFI_RETRY_TICKS) {
    have_server_ip = net_find_ip(SERVER_HOST, server_ip);
    last_wifi_try = tick;
  }
}

/* ------------------------------------------------------------ public */

void comms_init(void)
{
  if (COMMS_ENABLED == 0) {
    net_wifi_off();
    return;
  }
  if (net_wifi_present() == false) {
    return;                                  /* no Wi-Fi chip: tank still works */
  }
  wifi_module_found = true;
  power_wifi_on(true);                       /* Wi-Fi needs the light sleep */
  net_wifi_start(WIFI_SSID, WIFI_PASS);      /* does not wait */
  last_wifi_try = 0;
}

void comms_step(uint32_t tick)
{
  bool upload_due;
  bool command_due;

  if (COMMS_ENABLED == 0 || wifi_module_found == false) {
    return;
  }

  /* 1. once per second: check the Wi-Fi */
  if (tick % 10 == 0) {
    check_wifi(tick);
  }
  if (wifi_connected == false || have_server_ip == false) {
    return;
  }

  /* 2. busy with a request? then read the answer */
  if (job != JOB_NONE) {
    continue_job(tick);
    return;
  }

  /* 3. start a new request. If both are due, take turns, so the command
   *    read is not skipped when the uploads are fast (paid license). */
  upload_due = first_upload || tick - last_upload_tick >= UPLOAD_PERIOD_TICKS;
  command_due = tick - last_command_tick >= COMMAND_POLL_TICKS;

  if (upload_due && (command_due == false || last_job != JOB_UPLOAD)) {
    start_upload(tick);
    last_job = JOB_UPLOAD;
  } else if (command_due) {
    start_command_read(tick);
    last_job = JOB_READ_COMMAND;
  }
}

bool comms_wifi_connected(void)
{
  return wifi_connected;
}

int comms_uploads_ok(void)
{
  return uploads_ok;
}

int comms_uploads_failed(void)
{
  return uploads_failed;
}

const char *comms_debug_text(void)
{
  return debug_text;
}

long comms_last_command(void)
{
  return last_command_id;
}
