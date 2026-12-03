/*
 * cycle.c - everything that happens every 100 ms (see cycle.h)
 */
#include <Arduino.h>
#include "config.h"
#include "sensor.h"
#include "filter.h"
#include "statemachine.h"
#include "pump.h"
#include "buzzer.h"
#include "cycle.h"

/* test mode, set from the main loop, read in the interrupt -> volatile */
static volatile bool simulate = false;
static volatile bool simulate_fault = false;
static volatile int  simulate_level = 0;

/* sensor face to tank floor in mm; the HMI can change it (command 6) */
static volatile int  sensor_height_mm = SENSOR_TO_BOTTOM_MM;

/* for the debug print */
static volatile int  last_distance = 0;
static volatile bool last_valid = false;

void cycle_init(void)
{
  filter_reset();
  sm_init();
}

void cycle_run(uint32_t tick)
{
  int distance = 0;
  bool valid;
  int filtered;
  int level = 0;
  int state_before;

  /* ---- STEP 1: result of the measurement that started 100 ms ago ---- */
  valid = sensor_get_result(&distance);

  if (simulate) {
    /* test mode: pretend the sensor sees the fake level */
    distance = sensor_height_mm - simulate_level;
    valid = true;
    if (simulate_fault) {
      valid = false;
    }
  }

  /* a distance that is physically impossible is also invalid (F9) */
  if (valid && (distance < RANGE_MIN_MM || distance > sensor_height_mm + RANGE_EXTRA_MM)) {
    valid = false;
  }
  last_distance = distance;
  last_valid = valid;

  /* ---- STEP 2: filter, then distance -> water level ---- */
  if (valid) {
    filtered = filter_add(distance);
    level = sensor_height_mm - filtered;
    if (level < 0) {
      level = 0;
    }
  }

  /* ---- STEP 3: state machine ---- */
  state_before = sm_get_state();
  sm_update(valid, level);
  if (state_before != STATE_FAULT && sm_get_state() == STATE_FAULT) {
    filter_reset();          /* do not mix old readings with new ones later */
  }

  /* ---- STEP 4: outputs ---- */
  pump_update(sm_get_pump());
  buzzer_update(sm_buzzer_wanted(), tick);

  /* ---- STEP 5: start the next measurement ---- */
  sensor_start();
}

/* ------------------------------------ safe access from the main loop */

void cycle_get_status(tank_status_t *status)
{
  __disable_irq();
  sm_get_status(status);
  status->pump = pump_get_direction();     /* what the pump really does */
  __enable_irq();
}

int cycle_command_pump(int direction)
{
  int result;

  __disable_irq();
  result = sm_command_pump(direction);
  __enable_irq();
  return result;
}

int cycle_command_ack(void)
{
  int result;

  __disable_irq();
  result = sm_command_ack();
  __enable_irq();
  return result;
}

int cycle_command_thresholds(int crit_low_mm, int warn_low_mm, int warn_high_mm, int crit_high_mm)
{
  int result;

  __disable_irq();
  result = sm_command_thresholds(crit_low_mm, warn_low_mm, warn_high_mm, crit_high_mm);
  __enable_irq();
  return result;
}

int cycle_command_sensor_height(int height_mm)
{
  if (height_mm < SENSOR_HEIGHT_MIN_MM || height_mm > SENSOR_HEIGHT_MAX_MM) {
    return RESULT_BAD_HEIGHT;
  }
  __disable_irq();
  sensor_height_mm = height_mm;
  filter_reset();            /* old readings belong to the old height */
  __enable_irq();
  return RESULT_OK;
}

int cycle_get_sensor_height(void)
{
  return sensor_height_mm;
}

void cycle_simulate_level(int level_mm)
{
  simulate_level = level_mm;
  simulate_fault = false;
  simulate = true;
}

void cycle_simulate_fault(void)
{
  simulate_fault = true;
  simulate = true;
}

void cycle_use_real_sensor(void)
{
  simulate = false;
  simulate_fault = false;
  __disable_irq();
  filter_reset();
  __enable_irq();
}

bool cycle_is_simulating(void)
{
  return simulate;
}

int cycle_last_distance(void)
{
  return last_distance;
}

bool cycle_last_valid(void)
{
  return last_valid;
}
