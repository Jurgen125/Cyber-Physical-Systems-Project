/*
 * sensor.h - HC-SR04 ultrasonic sensor
 *
 * How a measurement goes:
 *   1. sensor_start()      : 12 us pulse on TRIG, stopwatch starts at 0
 *   2. echo interrupt      : rising edge -> remember the time
 *                            falling edge -> remember the time, done
 *   3. sensor_get_result() : 100 ms later, distance = pulse width * speed / 2
 */
#ifndef SENSOR_H
#define SENSOR_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* TRIG pin as output, ECHO pin with an interrupt on both edges. */
void sensor_init(void);

/* Send the trigger pulse and start a new measurement. */
void sensor_start(void);

/* Result of the last measurement. Returns false if there was no (complete)
 * echo or the echo was longer than 10 ms. */
bool sensor_get_result(int *distance_mm);

/* True while we are still waiting for the echo (then we may not deep-sleep,
 * because the stopwatch stops in deep sleep). */
bool sensor_busy(void);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_H */
