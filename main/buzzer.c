/*
 * buzzer.c - the local alarm (active buzzer on D5, pin high = sound)
 */
#include "config.h"
#include "gpio.h"
#include "buzzer.h"

void buzzer_init(void)
{
  gpio_make_output(BUZZER_PORT, BUZZER_BIT, 0);     /* start silent */
}

void buzzer_update(bool alarm, uint32_t tick)
{
  bool sound = false;

  if (alarm) {
    /* beep pattern: the first 5 ticks of every 10 ticks on */
    if ((tick % BEEP_PERIOD_TICKS) < BEEP_ON_TICKS) {
      sound = true;
    }
  }

  if (sound) {
    gpio_write(BUZZER_PORT, BUZZER_BIT, 1);
  } else {
    gpio_write(BUZZER_PORT, BUZZER_BIT, 0);
  }
}
