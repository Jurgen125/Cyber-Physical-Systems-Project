/*
 * FlowState - Wi-Fi communication with the gateway (see INTERFACE.md)
 *
 * C++ because the WiFiNINA library is C++. The rest of the firmware is C and
 * calls this module through the extern "C" functions in comms.h.
 *
 * Energy strategy:
 *  - UDP client instead of a web server: no TCP handshake, no listening socket.
 *  - WiFi.lowPowerMode(): the radio sleeps between access-point beacons.
 *  - The SAMD21 only talks to the Wi-Fi module (over SPI) when it sends a
 *    packet and in the few ticks after that, while waiting for the reply.
 *
 * Nothing in here blocks for more than a few milliseconds: connecting is
 * started with WiFiDrv::wifiSetPassphrase() (returns at once) and the
 * connection status is checked on later ticks.
 */
#include <Arduino.h>
#include <WiFiNINA.h>
#include <WiFiUdp.h>
#include "utility/wifi_drv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "comms.h"
#include "control.h"
#include "hal.h"

#if __has_include("secrets.h")
 #include "secrets.h"
#else
 #error "Copy main/secrets.example.h to main/secrets.h and fill in your Wi-Fi name, password and gateway IP"
#endif

#if COMMS_ENABLED && HOLD_WIFI_IN_RESET
 #error "COMMS_ENABLED needs HOLD_WIFI_IN_RESET 0 in config.h (the Wi-Fi module must not be held in reset)"
#endif

/* Result codes on top of cmd_result_t (0..3), see INTERFACE.md */
#define RES_BAD_THRESHOLDS  4
#define RES_UNKNOWN_CMD     5

/* Snapshot of the fields that trigger an immediate status packet */
typedef struct {
  uint8_t mode, vin, vout, alarm, acked, fault, init;
} change_key_t;

static WiFiUDP      s_udp;
static IPAddress    s_gateway(GATEWAY_IP_A, GATEWAY_IP_B, GATEWAY_IP_C, GATEWAY_IP_D);

static bool         s_enabled      = false;   /* false: no Wi-Fi module found  */
static bool         s_connected    = false;
static uint32_t     s_lastAttempt  = 0;       /* tick of the last connect try  */
static uint32_t     s_lastSend     = 0;       /* tick of the last status packet*/
static uint32_t     s_seq          = 0;       /* status packet counter         */
static uint8_t      s_replyWindow  = 0;       /* ticks left to look for reply  */
static bool         s_forceSend    = false;
static change_key_t s_lastKey;

/* Last processed command (echoed in every status packet) */
static uint32_t     s_cmdSeq       = 0;
static int          s_cmdRes       = 0;
static const char  *s_cmdWhy       = "ok";

/* Thresholds as last set (control.h has no getter), start from config.h */
static int16_t      s_thr[4] = { LEVEL_CRIT_LOW_MM, LEVEL_WARN_LOW_MM,
                                 LEVEL_WARN_HIGH_MM, LEVEL_CRIT_HIGH_MM };

static const char *const MODE_NAME[] = { "NORMAL", "WARNING", "CRITICAL", "FAULT" };

/* ------------------------------------------------------------ connection */

static void start_connect(uint32_t tick)
{
  /* Same call WiFi.begin() makes, but without WiFi.begin()'s wait loop,
   * which would block the safety loop for up to 10 s. */
  WiFiDrv::wifiSetPassphrase(WIFI_SSID, strlen(WIFI_SSID), WIFI_PASS, strlen(WIFI_PASS));
  s_lastAttempt = tick;
}

static void on_connected(void)
{
  s_connected = true;
  WiFi.lowPowerMode();                 /* modem sleep between AP beacons    */
  s_udp.stop();
  s_udp.begin(GATEWAY_PORT);
  s_forceSend = true;                  /* tell the gateway we are back      */
}

/* Check the link every second; retry every WIFI_RETRY_TICKS while down. */
static void manage_link(uint32_t tick)
{
  if ((tick % STATUS_PERIOD_TICKS) != 0) {
    return;
  }
  const bool up = (WiFi.status() == WL_CONNECTED);
  if (up && !s_connected) {
    on_connected();
  } else if (!up) {
    s_connected = false;
    if ((tick - s_lastAttempt) >= WIFI_RETRY_TICKS) {
      start_connect(tick);
    }
  }
}

/* --------------------------------------------------------------- sending */

static change_key_t make_key(const control_status_t *st)
{
  change_key_t k;
  k.mode  = (uint8_t)st->state;
  k.vin   = st->valve_in;
  k.vout  = st->valve_out;
  k.alarm = st->alarm;
  k.acked = st->alarm_acked;
  k.fault = st->sensor_fault;
  k.init  = st->initialising;
  return k;
}

static void send_status(uint32_t tick, const control_status_t *st)
{
  char buf[240];
  const int n = snprintf(buf, sizeof(buf),
    "{\"seq\":%lu,\"up\":%lu,\"lvl_mm\":%d,\"lvl_pct\":%u,\"vin\":%u,\"vout\":%u,"
    "\"mode\":\"%s\",\"alarm\":%u,\"acked\":%u,\"fault\":%u,\"init\":%u,"
    "\"thr\":[%d,%d,%d,%d],\"ack\":%lu,\"res\":%d,\"why\":\"%s\"}",
    (unsigned long)++s_seq, (unsigned long)tick,
    (int)st->level_mm, (unsigned)st->level_pct,
    (unsigned)st->valve_in, (unsigned)st->valve_out,
    MODE_NAME[st->state],
    (unsigned)st->alarm, (unsigned)st->alarm_acked,
    (unsigned)st->sensor_fault, (unsigned)st->initialising,
    s_thr[0], s_thr[1], s_thr[2], s_thr[3],
    (unsigned long)s_cmdSeq, s_cmdRes, s_cmdWhy);
  if (n <= 0 || n >= (int)sizeof(buf)) {
    return;
  }
  s_udp.beginPacket(s_gateway, GATEWAY_PORT);
  s_udp.write((const uint8_t *)buf, (size_t)n);
  s_udp.endPacket();

  s_lastSend    = tick;
  s_replyWindow = REPLY_WAIT_TICKS;
  s_forceSend   = false;
}

/* ------------------------------------------------------------- receiving */

/* Tiny JSON helpers: the reply format is fixed (INTERFACE.md section 3),
 * so searching for the key is enough and needs no JSON library. */
static bool json_long(const char *js, const char *key, long *out)
{
  const char *p = strstr(js, key);
  if (p == NULL) {
    return false;
  }
  p += strlen(key);
  char *end = NULL;
  const long v = strtol(p, &end, 10);
  if (end == p) {
    return false;
  }
  *out = v;
  return true;
}

/* Execute one command. Returns true if the outputs changed. */
static bool execute(const char *js)
{
  long seq = 0;
  if (!json_long(js, "\"cmd_seq\":", &seq) || seq <= 0 || (uint32_t)seq == s_cmdSeq) {
    return false;                      /* nothing new (or a repeat)         */
  }

  bool outputsChanged = false;
  long val = 0;
  const char *cmd = strstr(js, "\"cmd\":\"");
  cmd = (cmd != NULL) ? cmd + 7 : "";

  if (strncmp(cmd, "VIN\"", 4) == 0 || strncmp(cmd, "VOUT\"", 5) == 0) {
    const valve_id_t valve = (cmd[1] == 'I') ? VALVE_IN : VALVE_OUT;
    json_long(js, "\"val\":", &val);
    const cmd_result_t r = control_cmd_valve(valve, val != 0);
    s_cmdRes = (int)r;
    s_cmdWhy = control_result_text(r);
    outputsChanged = (r == CMD_OK);
  } else if (strncmp(cmd, "ACK\"", 4) == 0) {
    const cmd_result_t r = control_cmd_ack();
    s_cmdRes = (int)r;
    s_cmdWhy = control_result_text(r);
    outputsChanged = (r == CMD_OK);    /* buzzer goes quiet                 */
  } else if (strncmp(cmd, "THR\"", 4) == 0) {
    int t[4];
    const char *p = strstr(js, "\"thr\":[");
    if (p != NULL && sscanf(p + 7, "%d,%d,%d,%d", &t[0], &t[1], &t[2], &t[3]) == 4 &&
        control_set_thresholds((int16_t)t[1], (int16_t)t[2], (int16_t)t[0], (int16_t)t[3])) {
      for (uint8_t i = 0; i < 4; i++) {
        s_thr[i] = (int16_t)t[i];
      }
      s_cmdRes = (int)CMD_OK;
      s_cmdWhy = "ok";
    } else {
      s_cmdRes = RES_BAD_THRESHOLDS;
      s_cmdWhy = "invalid thresholds: need crit_low < warn_low < warn_high < crit_high";
    }
  } else {
    s_cmdRes = RES_UNKNOWN_CMD;
    s_cmdWhy = "unknown command";
  }

  s_cmdSeq    = (uint32_t)seq;
  s_forceSend = true;                  /* report the result right away      */
  return outputsChanged;
}

static bool poll_reply(void)
{
  if (s_replyWindow == 0) {
    return false;
  }
  s_replyWindow--;

  const int size = s_udp.parsePacket();
  if (size <= 0) {
    return false;
  }
  char js[160];
  const int n = s_udp.read((unsigned char *)js, sizeof(js) - 1);
  if (n <= 0) {
    return false;
  }
  js[n] = '\0';
  s_replyWindow = 0;                   /* got the answer for this packet    */
  return execute(js);
}

/* ------------------------------------------------------------ public API */

extern "C" void comms_init(void)
{
#if COMMS_ENABLED
  if (WiFi.status() == WL_NO_MODULE) { /* also resets/initialises the NINA  */
    s_enabled = false;
    return;
  }
  s_enabled = true;
  hal_set_wifi_active(true);           /* IDLE sleep: WiFiNINA needs millis() */
  memset(&s_lastKey, 0xFF, sizeof(s_lastKey));
  start_connect(0);
#endif
}

extern "C" bool comms_step(uint32_t tick)
{
  if (!s_enabled) {
    return false;
  }
  manage_link(tick);
  if (!s_connected) {
    return false;
  }

  const bool outputsChanged = poll_reply();

  control_status_t st;
  control_get_status(&st);
  const change_key_t key = make_key(&st);
  if (memcmp(&key, &s_lastKey, sizeof(key)) != 0) {
    s_forceSend = true;
    s_lastKey = key;
  }

  /* After a command the state machine has already changed; outputs_update()
   * is called by the caller, but the status we send reflects the new state. */
  if (s_forceSend || (tick - s_lastSend) >= STATUS_PERIOD_TICKS) {
    send_status(tick, &st);
  }
  return outputsChanged;
}

extern "C" bool comms_connected(void)
{
  return s_connected;
}
