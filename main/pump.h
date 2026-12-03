/*
 * pump.h - one pump in two directions with an H-bridge of 4 MOSFETs
 */
#ifndef PUMP_H
#define PUMP_H

#ifdef __cplusplus
extern "C" {
#endif

/* All 4 pins as outputs, all MOSFETs off. Call this first in setup(). */
void pump_init(void);

/* Every 100 ms: what should the pump do? (PUMP_STOP / PUMP_FILL / PUMP_DRAIN)
 * When the direction turns around, the pump first stops for one cycle
 * (100 ms) before it starts the other way. */
void pump_update(int wanted);

/* What the pump is really doing now. */
int pump_get_direction(void);

#ifdef __cplusplus
}
#endif

#endif /* PUMP_H */
