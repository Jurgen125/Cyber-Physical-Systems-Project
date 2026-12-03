/*
 * buzzer.h - the local alarm
 */
#ifndef BUZZER_H
#define BUZZER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void buzzer_init(void);

/* Every 100 ms. When alarm is true the buzzer beeps 0.5 s on, 0.5 s off. */
void buzzer_update(bool alarm, uint32_t tick);

#ifdef __cplusplus
}
#endif

#endif /* BUZZER_H */
