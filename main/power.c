/*
 * power.c - energy saving
 *
 * Two sleep modes of the SAMD21 (datasheet chapter PM, "Sleep Mode Controller"):
 *
 *   IDLE    : only the processor stops. All clocks keep running, so the
 *             USB, millis() and the Wi-Fi library keep working.
 *             We use this when Wi-Fi or the serial monitor is on.
 *   STANDBY : (deep sleep) almost everything stops, only clocks with
 *             RUNSTDBY keep running. Our 100 ms timer (TC3 on the 32 kHz
 *             crystal) still runs and wakes us up. Only possible without
 *             Wi-Fi and without USB serial, and not while we wait for an
 *             echo (the stopwatch TC4 would stop).
 *
 * The processor sleeps with the WFI instruction (Wait For Interrupt) and
 * wakes up on the next interrupt.
 */
#include <Arduino.h>
#include "config.h"
#include "sensor.h"
#include "timer.h"
#include "power.h"

static bool wifi_is_on = false;

void power_init(void)
{
  /* Switch off the bus clocks of peripherals we never use:
   * ADC, DAC, analog comparator, touch (PTC), I2S, TCC0-2, TC5.
   * (If you ever use analogRead() or analogWrite(), remove this.) */
  PM->APBCMASK.reg &= ~(PM_APBCMASK_ADC | PM_APBCMASK_DAC | PM_APBCMASK_AC |
                        PM_APBCMASK_PTC | PM_APBCMASK_I2S |
                        PM_APBCMASK_TCC0 | PM_APBCMASK_TCC1 | PM_APBCMASK_TCC2 |
                        PM_APBCMASK_TC5);

  /* IDLE level 0 = stop only the processor clock */
  PM->SLEEP.reg = 0;
}

void power_wifi_on(bool on)
{
  wifi_is_on = on;
}

void power_sleep(void)
{
  bool deep_sleep_allowed = false;

  if (DEBUG_SERIAL == 0 && wifi_is_on == false && sensor_busy() == false) {
    deep_sleep_allowed = true;
  }

  /* Interrupts off while we decide: if the 100 ms interrupt came just now,
   * we do not go to sleep but handle it first. (A waiting interrupt still
   * wakes up WFI, and runs as soon as we switch interrupts on again.) */
  __disable_irq();
  if (timer_new_tick_waiting() == false) {
    if (deep_sleep_allowed) {
      SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;      /* STANDBY */
    } else {
      SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;     /* IDLE    */
    }
    __DSB();
    __WFI();                                   /* sleep ... zzz */
  }
  __enable_irq();
}
