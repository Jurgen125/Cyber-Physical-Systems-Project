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
 * The safety loop does not depend on Wi-Fi. The web server (later) plugs in
 * where marked "WEB SERVER HOOK" below.
 *
 * Files:  config.h    pins, thresholds, timing
 *         hal.*       bare-metal GPIO, timers, ISR, sleep
 *         filter.h    edge filter
 *         control.*   state machine, command interface
 */
#include "config.h"
#include "hal.h"
#include "filter.h"
#include "control.h"

static filter_t g_filter;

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
  /* The sensor is powered only while it is needed. */
  hal_sensor_power(false);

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
  hal_start_sampling();
}

void loop()
{
  if (hal_take_sample_flag()) {
    sample_step();
  }

  /* ---- WEB SERVER HOOK (later) -----------------------------------------
   * Call hal_set_wifi_active(true) when the Wi-Fi is started (this forces
   * IDLE sleep: STANDBY stops the CPU clock). Then handle HTTP requests here:
   *
   *   control_status_t st;  control_get_status(&st);          // -> JSON
   *   cmd_result_t r = control_cmd_valve(VALVE_IN, true);     // POST valve
   *   cmd_result_t r = control_cmd_ack();                     // POST ack
   *   control_result_text(r)                                  // reject reason
   *   outputs_update();                                       // after an accepted command
   * --------------------------------------------------------------------- */

  hal_sleep();
}