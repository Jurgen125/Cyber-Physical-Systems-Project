/*
 * cycle.h - everything that happens every 100 ms (called from the TC3 interrupt)
 *
 *   1. take the result of the measurement that started 100 ms ago
 *   2. filter it and turn the distance into a water level
 *   3. run the state machine
 *   4. drive the pump (H-bridge) and the buzzer
 *   5. start the next measurement
 *
 * Because this runs inside the interrupt, the tank stays safe even when the
 * main loop is busy with Wi-Fi for a while.
 *
 * The main loop may only touch the state machine through the functions below:
 * they switch the interrupts off for a moment, so the interrupt and the main
 * loop never change the same data at the same time.
 */
#ifndef CYCLE_H
#define CYCLE_H

#include <stdint.h>
#include <stdbool.h>
#include "statemachine.h"

#ifdef __cplusplus
extern "C" {
#endif

void cycle_init(void);

/* The 100 ms cycle. Only called by TC3_Handler() in timer.c. */
void cycle_run(uint32_t tick);

/* Safe copy of the tank status for the main loop.
 * status->pump is what the pump is REALLY doing. */
void cycle_get_status(tank_status_t *status);

/* Commands from the main loop (ThingSpeak or serial monitor) */
int cycle_command_pump(int direction);
int cycle_command_ack(void);
int cycle_command_thresholds(int crit_low_mm, int warn_low_mm, int warn_high_mm, int crit_high_mm);

/* Sensor height (sensor face to tank floor) in mm, set from the HMI */
int cycle_command_sensor_height(int height_mm);
int cycle_get_sensor_height(void);

/* Test mode (serial monitor): use a fake level instead of the sensor */
void cycle_simulate_level(int level_mm);
void cycle_simulate_fault(void);
void cycle_use_real_sensor(void);
bool cycle_is_simulating(void);

/* For the debug print: last raw distance and if it was valid */
int  cycle_last_distance(void);
bool cycle_last_valid(void);

#ifdef __cplusplus
}
#endif

#endif /* CYCLE_H */
