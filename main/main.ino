/*
 * FlowState - water tank level monitoring and valve control
 * Arduino MKR WiFi 1010 (SAMD21G18A)
 *
 * Data flow, once per 100 ms:
 *
 *   TC3 timer ISR (register level, ~15 us)
 *       -> triggers the HC-SR04, sets a flag
 *   main loop
 *       -> measures the echo pulse (TC4 timestamps, 10 ms timeout)
 *       -> validates the reading, median-5 + moving-average filter
 *       -> state machine (NORMAL / WARNING / CRITICAL / FAULT)
 *       -> output driver (relays, buzzer) through PORT registers
 *       -> sleep until the next timer interrupt
 *
 * The safety loop does not depend on Wi-Fi. Once per sample, comms.c
 * sends the status to the gateway (UDP) and executes an operator command
 * from the gateway's reply (see INTERFACE.md).
 *
 * Files:  config.h    pins, thresholds, timing
 *         hal.*       bare-metal GPIO, timers, ISR, sleep
 *         filter.*    edge filter
 *         control.*   state machine, command interface
 *         comms.*     Wi-Fi link to the gateway / dashboard
 *         main.ino    also holds the net_* wrappers around the WiFiNINA
 *                     library (a C++ library, so it cannot be called from .c)
 */
#include "config.h"
#include "hal.h"
#include "filter.h"
#include "control.h"
#include "comms.h"

#include <WiFiNINA.h>
#include <WiFiUdp.h>
#include "utility/wifi_drv.h"

static filter_t g_filter;

/* ---- Wi-Fi driver wrappers for comms.c ----------------------------------
 * WiFiNINA is C++, so these few calls live here. All protocol and control
 * logic is in comms.c. Declarations (with C linkage) are in comms.h. */
static WiFiUDP g_udp;

bool net_wifi_present(void)
{
  return WiFi.status() != WL_NO_MODULE;
}

void net_wifi_connect(const char *ssid, const char *pass)
{
  /* The same call WiFi.begin() makes, but without WiFi.begin()'s wait loop,
   * which would block the safety loop for up to 10 s. */
  WiFiDrv::wifiSetPassphrase(ssid, strlen(ssid), pass, strlen(pass));
}

bool net_wifi_connected(void)
{
  return WiFi.status() == WL_CONNECTED;
}

void net_wifi_low_power(void)
{
  WiFi.lowPowerMode();                 /* modem sleep between AP beacons */
}

void net_udp_open(uint16_t local_port)
{
  g_udp.stop();
  g_udp.begin(local_port);
}

void net_udp_send(const uint8_t ip[4], uint16_t port, const char *data, size_t len)
{
  g_udp.beginPacket(IPAddress(ip[0], ip[1], ip[2], ip[3]), port);
  g_udp.write((const uint8_t *)data, len);
  g_udp.endPacket();
}

int net_udp_receive(char *buf, size_t max)
{
  if (g_udp.parsePacket() <= 0) {
    return 0;
  }
  const int n = g_udp.read((unsigned char *)buf, max);
  return (n > 0) ? n : 0;
}

#if DEBUG_SERIAL
static const char *const STATE_NAME[] = { "NORMAL", "WARNING", "CRITICAL", "FAULT" };
#endif

/* Push the state machine's decisions to the hardware. */
static void outputs_update(void)
{
  /* Ask the state machine what the three outputs should be.
   * The hardware layer then applies the valve interlock and buzzer polarity. */
  bool in = false;
  bool out = false;
  bool alarm = false;
  control_get_outputs(&in, &out, &alarm);

  /* Repeat a half-second beep during every 1-second alarm period.
   * This pattern saves power while keeping the buzzer noticeable. */
  const bool buzzer = alarm && ((hal_tick() % BEEP_PERIOD_TICKS) < BEEP_ON_TICKS);
  hal_outputs_apply(in, out, buzzer);
}

/* Complete one 100 ms measurement cycle:
 * read the sensor, validate and filter the result, update the state machine,
 * then immediately update all outputs. */
static void sample_step(void)
{
  uint16_t dist_mm = 0;
  bool valid = hal_sensor_read_mm(&dist_mm);

  /* A returned reading that is outside the physical sensor range is invalid.
   * Invalid readings are handled as sensor faults by the control module. */
  if (valid && (dist_mm < RANGE_MIN_MM || dist_mm > RANGE_MAX_MM)) {
    valid = false;
  }

  int16_t filtered_mm = 0;
  int16_t level_mm = 0;
  if (valid) {
    /* Convert the distance from the sensor to the water surface into
     * the distance from the tank floor: floor distance minus surface distance. */
    filtered_mm = filter_push(&g_filter, (int16_t)dist_mm);
    level_mm = (int16_t)(SENSOR_TO_BOTTOM_MM - filtered_mm);
  }

  /* The before/after comparison detects a new fault.
   * Filtered samples are then cleared so stale data cannot affect recovery. */
  const fsm_state_t before = control_state();
  control_update(valid, level_mm);
  if (before != ST_FAULT && control_state() == ST_FAULT) {
    filter_reset(&g_filter);
  }

  outputs_update();

#if DEBUG_SERIAL
  /* Print a dashboard-friendly CSV line every DEBUG_PRINT_PERIOD_TICKS.
   * Each line contains one measurement and the resulting valve/alarm state. */
  if ((hal_tick() % DEBUG_PRINT_PERIOD_TICKS) == 0) {
    control_status_t st;
    control_get_status(&st);
    char buf[112];
    snprintf(buf, sizeof(buf), "%lu,%s,%u,%d,%d,%s,in=%d,out=%d,alarm=%d,ovr=%u",
             (unsigned long)hal_tick(),
             valid ? "ok" : "INVALID",
             (unsigned)dist_mm, (int)filtered_mm, (int)st.level_mm,
             STATE_NAME[st.state],
             st.valve_in, st.valve_out, st.alarm, (unsigned)hal_overruns());
    Serial.println(buf);
  }
#endif
}

void setup()
{
#if DEBUG_SERIAL
  Serial.begin(115200);                              /* do not wait for a host: must also run on a wall adapter */
  Serial.println("tick,reading,raw_mm,filtered_mm,level_mm,state,valves,alarm,overruns");
#endif

  control_init();
  filter_reset(&g_filter);
  hal_init();               /* outputs go to the safe state first */
  comms_init();             /* Wi-Fi: starts connecting, does not wait */
  hal_start_sampling();
}

void loop()
{
  if (hal_take_sample_flag()) {
    sample_step();

    /* Status to the gateway, operator command from its reply.
     * An accepted command changes the state machine's outputs, so they are
     * pushed to the relays/buzzer straight away. */
    if (comms_step(hal_tick())) {
      outputs_update();
    }
  }

  hal_sleep();
}