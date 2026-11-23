/*
 * FlowState - hardware layer (bare-metal, SAMD21)
 *
 * This file contains all direct board hardware operations.
 * control.c decides what should happen; hal.c decides how pins and timers
 * make that happen on the MKR WiFi 1010.
 */
#ifndef FLOWSTATE_HAL_H
#define FLOWSTATE_HAL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Configure pins, clocks and timers.
 * Valves and the buzzer are placed in their safe states before timer setup.
 * This function does not start measurements yet. */
void hal_init(void);

/* Power the sensor and start the 100 ms timer. Call last in setup(). */
void hal_start_sampling(void);

/* True once per 100 ms period (set by the timer ISR). Clears the flag. */
bool hal_take_sample_flag(void);

/* Number of 100 ms ticks since start (increments in the ISR). */
uint32_t hal_tick(void);

/* How many times a sample was not handled before the next tick arrived. */
uint8_t hal_overruns(void);

/* Measure the echo pulse and convert it to a distance in millimetres.
 * Returns false when the echo is missing or the pulse exceeds the timeout. */
bool hal_sensor_read_mm(uint16_t *distance_mm);

/* Switch the sensor supply. */
void hal_sensor_power(bool on);

/* Drive the outputs through the PORT registers. Enforces the valve
 * interlock: if both valves are requested open, both are closed. */
void hal_outputs_apply(bool valve_in_open, bool valve_out_open, bool buzzer_on);

/* Sleep until the next interrupt. STANDBY when DEBUG_SERIAL is 0 and the
 * Wi-Fi is not active, otherwise IDLE. */
void hal_sleep(void);

/* Call with true while the Wi-Fi/web server is running: forces IDLE sleep
 * because STANDBY stops the CPU clock (and millis()). */
void hal_set_wifi_active(bool active);

#ifdef __cplusplus
}
#endif

#endif /* FLOWSTATE_HAL_H */
