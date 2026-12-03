/*
 * power.h - energy saving: unused parts off and sleep between the cycles
 */
#ifndef POWER_H
#define POWER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Switch off the clocks of peripherals we do not use, choose the sleep mode. */
void power_init(void);

/* Tell power.c that Wi-Fi is on (then we may only use the light sleep). */
void power_wifi_on(bool on);

/* Sleep until the next interrupt (100 ms timer, echo, ...). */
void power_sleep(void);

#ifdef __cplusplus
}
#endif

#endif /* POWER_H */
