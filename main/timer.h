/*
 * timer.h - the 100 ms heartbeat (TC3) and the microsecond stopwatch (TC4)
 */
#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Set up TC3 (100 ms interrupt) and TC4 (stopwatch). Does not start yet. */
void timer_init(void);

/* Start the 100 ms interrupt. Call this as the last thing in setup(). */
void timer_start(void);

/* True once after every 100 ms interrupt (the flag is cleared by reading). */
bool timer_new_tick(void);

/* Same, but only looks: the flag is NOT cleared (used by power_sleep). */
bool timer_new_tick_waiting(void);

/* Number of 100 ms ticks since start. */
uint32_t timer_ticks(void);

/* Stopwatch: restart at 0, and read the time (3 counts per microsecond). */
void timer_stopwatch_restart(void);
uint16_t timer_stopwatch_read(void);

#ifdef __cplusplus
}
#endif

#endif /* TIMER_H */
