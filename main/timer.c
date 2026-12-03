/*
 * timer.c - the 100 ms heartbeat (TC3) and the microsecond stopwatch (TC4)
 *
 * TC3: every 100 ms an interrupt. The interrupt routine TC3_Handler() runs
 *      the complete control cycle (cycle.c): measure, filter, state machine,
 *      pump, buzzer. After that it wakes up the main loop, which does the
 *      ThingSpeak communication.
 *      Clock: 32.768 kHz crystal -> generator 4 -> TC3, prescaler 16
 *             = 2048 Hz, so 205 counts = 100.1 ms.
 *      This clock keeps running when the processor sleeps.
 *
 * TC4: free running 16-bit counter on 48 MHz / 16 = 3 MHz. We use it as a
 *      stopwatch for the echo pulse of the ultrasonic sensor.
 *
 * Everything is set up with registers (SAMD21 datasheet: GCLK, PM, TC, NVIC).
 */
#include <Arduino.h>
#include "config.h"
#include "timer.h"
#include "cycle.h"

static volatile bool     new_tick = false;  /* set in the interrupt        */
static volatile uint32_t tick_count = 0;

/* ------------------------------------------------------------ helpers */

static void wait_for_gclk(void)
{
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) {
    /* wait until the clock settings are copied */
  }
}

static void wait_for_tc3(void)
{
  while (TC3->COUNT8.STATUS.reg & TC_STATUS_SYNCBUSY) {
  }
}

static void wait_for_tc4(void)
{
  while (TC4->COUNT16.STATUS.reg & TC_STATUS_SYNCBUSY) {
  }
}

/* ---------------------------------------------------- TC3: 100 ms tick */

static void setup_tc3(void)
{
  /* 1. Give TC3 its bus clock */
  PM->APBCMASK.reg |= PM_APBCMASK_TC3;

  /* 2. Clock generator 4 = 32.768 kHz crystal, also running in standby */
  SYSCTRL->XOSC32K.bit.RUNSTDBY = 1;
  GCLK->GENDIV.reg = GCLK_GENDIV_ID(TICK_GCLK_GEN) | GCLK_GENDIV_DIV(1);
  wait_for_gclk();
  GCLK->GENCTRL.reg = GCLK_GENCTRL_ID(TICK_GCLK_GEN) | GCLK_GENCTRL_SRC_XOSC32K |
                      GCLK_GENCTRL_GENEN | GCLK_GENCTRL_RUNSTDBY;
  wait_for_gclk();

  /* 3. Connect generator 4 to TC3 */
  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_ID_TCC2_TC3 | GCLK_CLKCTRL_GEN(TICK_GCLK_GEN) |
                      GCLK_CLKCTRL_CLKEN;
  wait_for_gclk();

  /* 4. Reset TC3, then: 8-bit counter, divide by 16, keep running in standby */
  TC3->COUNT8.CTRLA.reg = TC_CTRLA_SWRST;
  while (TC3->COUNT8.CTRLA.reg & TC_CTRLA_SWRST) {
  }
  TC3->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 | TC_CTRLA_WAVEGEN_NFRQ |
                          TC_CTRLA_PRESCALER_DIV16 | TC_CTRLA_RUNSTDBY;
  wait_for_tc3();

  /* 5. Count 0..204 and then overflow: 205 counts = 100 ms */
  TC3->COUNT8.PER.reg = TICK_COUNTS - 1;
  wait_for_tc3();

  /* 6. Interrupt on overflow */
  TC3->COUNT8.INTFLAG.reg = TC_INTFLAG_OVF;      /* clear an old flag */
  TC3->COUNT8.INTENSET.reg = TC_INTENSET_OVF;

  NVIC_DisableIRQ(TC3_IRQn);
  NVIC_ClearPendingIRQ(TC3_IRQn);
  NVIC_SetPriority(TC3_IRQn, 1);                 /* echo interrupt (0) goes first */
  NVIC_EnableIRQ(TC3_IRQn);
}

/* ------------------------------------------------- TC4: the stopwatch */

static void setup_tc4(void)
{
  PM->APBCMASK.reg |= PM_APBCMASK_TC4;

  /* generator 0 = 48 MHz main clock -> TC4 */
  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_ID_TC4_TC5 | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_CLKEN;
  wait_for_gclk();

  TC4->COUNT16.CTRLA.reg = TC_CTRLA_SWRST;
  while (TC4->COUNT16.CTRLA.reg & TC_CTRLA_SWRST) {
  }
  TC4->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 | TC_CTRLA_WAVEGEN_NFRQ |
                           TC_CTRLA_PRESCALER_DIV16;   /* 48 MHz / 16 = 3 MHz */
  wait_for_tc4();
  TC4->COUNT16.CTRLA.reg |= TC_CTRLA_ENABLE;
  wait_for_tc4();
}

void timer_stopwatch_restart(void)
{
  TC4->COUNT16.CTRLBSET.reg = TC_CTRLBSET_CMD_RETRIGGER;   /* back to 0 */
  wait_for_tc4();
}

uint16_t timer_stopwatch_read(void)
{
  /* On the SAMD21 you first have to ask for a fresh copy of COUNT
   * (READREQ, COUNT is at address 0x10), then wait, then read it. */
  TC4->COUNT16.READREQ.reg = TC_READREQ_RREQ | TC_READREQ_ADDR(0x10);
  wait_for_tc4();
  return TC4->COUNT16.COUNT.reg;
}

/* ------------------------------------------------------- public parts */

void timer_init(void)
{
  setup_tc4();
  setup_tc3();
}

void timer_start(void)
{
  TC3->COUNT8.CTRLA.reg |= TC_CTRLA_ENABLE;
  wait_for_tc3();
}

bool timer_new_tick(void)
{
  bool result;

  __disable_irq();          /* read and clear together, no interrupt in between */
  result = new_tick;
  new_tick = false;
  __enable_irq();

  return result;
}

bool timer_new_tick_waiting(void)
{
  return new_tick;
}

uint32_t timer_ticks(void)
{
  return tick_count;
}

/* ------------------------------------- the interrupt, every 100 ms */

void TC3_Handler(void)
{
  if (TC3->COUNT8.INTFLAG.reg & TC_INTFLAG_OVF) {
    TC3->COUNT8.INTFLAG.reg = TC_INTFLAG_OVF;    /* clear the flag */

    tick_count = tick_count + 1;

    /* measure -> filter -> state machine -> pump and buzzer (cycle.c) */
    cycle_run(tick_count);

    /* wake up the main loop for the communication part */
    new_tick = true;
  }
}
