/*
 * sensor.c - HC-SR04 ultrasonic sensor with an echo interrupt
 *
 * The echo pin (D2 = PA10) is connected to the External Interrupt
 * Controller (EIC) line EXTINT[10]. The EIC gives an interrupt on BOTH edges
 * of the echo pulse. In the interrupt we read the stopwatch (TC4), so we do
 * not have to wait in a loop for the echo and the processor can sleep.
 *
 * Registers (SAMD21 datasheet, chapter EIC):
 *   PM->APBAMASK  : bus clock for the EIC
 *   GCLK->CLKCTRL : clock for the edge detection
 *   EIC->CONFIG[n]: 4 bits per line, SENSE = 3 means "both edges"
 *   EIC->INTENSET : interrupt on for our line
 *   EIC->INTFLAG  : which line caused the interrupt (write 1 to clear)
 *
 * Note: because we write EIC_Handler ourselves, attachInterrupt() of Arduino
 * may not be used anywhere in this program.
 */
#include <Arduino.h>
#include "config.h"
#include "gpio.h"
#include "timer.h"
#include "sensor.h"

#define ECHO_MASK          (1UL << ECHO_EXTINT)
#define ECHO_TIMEOUT_TICKS (ECHO_TIMEOUT_US * ECHO_TICKS_PER_US)   /* 30000 */
#define TRIG_PULSE_TICKS   (TRIG_PULSE_US * ECHO_TICKS_PER_US)     /* 36    */

/* filled in by the echo interrupt */
static volatile bool     waiting = false;
static volatile bool     got_rise = false;
static volatile bool     got_fall = false;
static volatile uint16_t rise_time = 0;
static volatile uint16_t fall_time = 0;

static void wait_for_eic(void)
{
  while (EIC->STATUS.reg & EIC_STATUS_SYNCBUSY) {
  }
}

void sensor_init(void)
{
  int config_index;
  int shift;

  /* TRIG: output, low */
  gpio_make_output(TRIG_PORT, TRIG_BIT, 0);

  /* ECHO: input with pull-down, then connect it to the EIC (function A = 0) */
  gpio_make_input_pulldown(ECHO_PORT, ECHO_BIT);
  gpio_set_peripheral(ECHO_PORT, ECHO_BIT, 0);

  /* bus clock and edge-detection clock (48 MHz generator 0) for the EIC */
  PM->APBAMASK.reg |= PM_APBAMASK_EIC;
  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_ID_EIC | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_CLKEN;
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) {
  }

  /* the EIC must be off while we change CONFIG */
  EIC->CTRL.reg = 0;
  wait_for_eic();

  /* CONFIG[0] is for lines 0-7, CONFIG[1] for lines 8-15, 4 bits per line */
  config_index = ECHO_EXTINT / 8;
  shift = (ECHO_EXTINT % 8) * 4;
  EIC->CONFIG[config_index].reg &= ~(0xFUL << shift);
  EIC->CONFIG[config_index].reg |= (EIC_CONFIG_SENSE0_BOTH_Val << shift);

  EIC->INTFLAG.reg = ECHO_MASK;          /* clear an old flag */
  EIC->INTENSET.reg = ECHO_MASK;         /* interrupt on for the echo line */

  EIC->CTRL.reg = EIC_CTRL_ENABLE;
  wait_for_eic();

  NVIC_DisableIRQ(EIC_IRQn);
  NVIC_ClearPendingIRQ(EIC_IRQn);
  NVIC_SetPriority(EIC_IRQn, 0);         /* highest: exact timestamps */
  NVIC_EnableIRQ(EIC_IRQn);
}

void sensor_start(void)
{
  got_rise = false;
  got_fall = false;
  waiting = true;

  /* stopwatch to 0, then a 12 us pulse on TRIG */
  timer_stopwatch_restart();
  gpio_write(TRIG_PORT, TRIG_BIT, 1);
  while (timer_stopwatch_read() < TRIG_PULSE_TICKS) {
    /* wait 12 us */
  }
  gpio_write(TRIG_PORT, TRIG_BIT, 0);
}

bool sensor_get_result(int *distance_mm)
{
  uint32_t pulse_ticks;

  waiting = false;

  /* no echo at all, or the echo did not end */
  if (got_rise == false || got_fall == false) {
    return false;
  }

  pulse_ticks = (uint16_t)(fall_time - rise_time);

  /* echo longer than 10 ms -> invalid (requirement: no echo within 10 ms) */
  if (pulse_ticks > ECHO_TIMEOUT_TICKS) {
    return false;
  }

  /* distance = time * speed of sound / 2 (the sound goes there and back)
   * time in us = pulse_ticks / 3
   * mm = us * 343 m/s / 2000                                             */
  *distance_mm = (int)((pulse_ticks * SOUND_SPEED_M_S) / (2000UL * ECHO_TICKS_PER_US));
  return true;
}

bool sensor_busy(void)
{
  return waiting;
}

/* ------------------------------ echo interrupt (both edges of the echo) */

void EIC_Handler(void)
{
  uint16_t now;

  if (EIC->INTFLAG.reg & ECHO_MASK) {
    EIC->INTFLAG.reg = ECHO_MASK;        /* clear the flag */
    now = timer_stopwatch_read();

    if (gpio_read(ECHO_PORT, ECHO_BIT)) {
      /* pin is high now: this was the rising edge, the echo starts */
      rise_time = now;
      got_rise = true;
    } else if (got_rise) {
      /* pin is low now: falling edge, the echo is finished */
      fall_time = now;
      got_fall = true;
      waiting = false;
    }
  }
}
