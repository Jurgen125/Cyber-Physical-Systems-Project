/*
 * FlowState - hardware layer (bare-metal, SAMD21G18A)
 *
 * Register-level:  GPIO (PORT), sample timer TC3 + its ISR, echo timer TC4,
 *                  GCLK routing, sleep modes.
 * Arduino core:    only used for startup, USB serial, and the pin lookup table
 *                  g_APinDescription (maps an Arduino pin number to port/bit).
 */
#include <Arduino.h>
#include "config.h"
#include "hal.h"

/* ---------------------------------------------------------------------
 * Derived timing constants and compile-time checks
 * --------------------------------------------------------------------- */
#define TICK_COUNTS          ((TICK_TC_HZ * SAMPLE_PERIOD_MS + 500UL) / 1000UL)   /* 205 */
#define SENSOR_WARMUP_COUNTS ((TICK_TC_HZ * SENSOR_WARMUP_MS + 999UL) / 1000UL)
#define ECHO_TIMEOUT_TICKS   ((uint32_t)ECHO_TIMEOUT_US * ECHO_TICKS_PER_US)
#define TRIG_PULSE_TICKS     ((uint32_t)TRIG_PULSE_US * ECHO_TICKS_PER_US)

/* These compile-time tests stop the build if a configured value cannot fit
 * into the selected timer or clock setup. */
#if TICK_COUNTS < 2 || TICK_COUNTS > 256
#error "SAMPLE_PERIOD_MS does not fit the 8-bit TC3 counter at this prescaler"
#endif
#if SENSOR_WARMUP_COUNTS + 1 >= TICK_COUNTS
#error "SENSOR_WARMUP_MS is longer than the sample period"
#endif
#if (F_CPU / 16UL / 1000000UL) != ECHO_TICKS_PER_US
#error "ECHO_TICKS_PER_US must equal F_CPU / 16 / 1 MHz"
#endif
#if (ECHO_TIMEOUT_US * ECHO_TICKS_PER_US) >= 65536
#error "echo timeout must fit the 16-bit TC4 counter"
#endif

#define HAL_DEEP_SLEEP_ENABLED  (!DEBUG_SERIAL)

#define RELAY_INACTIVE_LEVEL    (RELAY_ACTIVE_LOW ? 1 : 0)
#define RELAY_ACTIVE_LEVEL      (RELAY_ACTIVE_LOW ? 0 : 1)
#define BUZZER_ON_LEVEL         (BUZZER_ACTIVE_HIGH ? 1 : 0)
#define BUZZER_OFF_LEVEL        (BUZZER_ACTIVE_HIGH ? 0 : 1)
#define SENSOR_PWR_ON_LEVEL     (SENSOR_PWR_ACTIVE_HIGH ? 1 : 0)
#define SENSOR_PWR_OFF_LEVEL    (SENSOR_PWR_ACTIVE_HIGH ? 0 : 1)

/* ---------------------------------------------------------------------
 * State shared with the ISR
 * --------------------------------------------------------------------- */
static volatile bool     s_sampleDue = false;
static volatile uint32_t s_tick      = 0;
static volatile uint8_t  s_overruns  = 0;
static bool              s_wifiActive = false;

/* ---------------------------------------------------------------------
 * GPIO - direct PORT register access
 * --------------------------------------------------------------------- */
typedef struct {
  uint8_t  port;   /* PORTA or PORTB; the number comes from the Arduino board table */
  uint8_t  bit;    /* pin number inside the port */
  uint32_t mask;   /* 1 << bit */
} pin_t;

static pin_t s_trig;
static pin_t s_echo;
static pin_t s_valveIn;
static pin_t s_valveOut;
static pin_t s_buzzer;
static pin_t s_sensorPwr;

static pin_t pin_from_arduino(uint8_t arduinoPin)
{
  pin_t p;
  p.port = (uint8_t)g_APinDescription[arduinoPin].ulPort;
  p.bit  = (uint8_t)g_APinDescription[arduinoPin].ulPin;
  p.mask = 1UL << p.bit;
  return p;
}

static inline void gpio_write(const pin_t *p, bool high)
{
  if (high) {
    PORT->Group[p->port].OUTSET.reg = p->mask;
  } else {
    PORT->Group[p->port].OUTCLR.reg = p->mask;
  }
}

static inline bool gpio_read(const pin_t *p)
{
  /* Reading the IN register returns the voltage currently seen at the pin.
   * A high echo pin means the sensor is sending a pulse or is stuck high. */
  return (PORT->Group[p->port].IN.reg & p->mask) != 0;
}

/* Plain GPIO output. The output level is loaded BEFORE the direction is
 * switched, so the pin never glitches through the wrong level. */
static void gpio_cfg_output(const pin_t *p, bool initialHigh)
{
  PORT->Group[p->port].PINCFG[p->bit].reg = 0;       /* GPIO, no mux, no pull, no input buffer */
  gpio_write(p, initialHigh);
  PORT->Group[p->port].DIRSET.reg = p->mask;
}

/* Input with the input buffer on and an internal pull-down (OUT=0 selects
 * pull-down), so a missing sensor reads as "no echo" instead of noise. */
static void gpio_cfg_input_pulldown(const pin_t *p)
{
  PORT->Group[p->port].DIRCLR.reg = p->mask;
  PORT->Group[p->port].OUTCLR.reg = p->mask;
  PORT->Group[p->port].PINCFG[p->bit].reg = PORT_PINCFG_INEN | PORT_PINCFG_PULLEN;
}

static inline void relay_drive(const pin_t *p, bool energise)
{
  gpio_write(p, energise ? RELAY_ACTIVE_LEVEL : RELAY_INACTIVE_LEVEL);
}

/* ---------------------------------------------------------------------
 * TC4: free-running 16-bit timestamp, 3 MHz (GCLK0 48 MHz / 16)
 * --------------------------------------------------------------------- */
static inline void tc4_wait_sync(void)
{
  while (TC4->COUNT16.STATUS.reg & TC_STATUS_SYNCBUSY) { }
}

/* COUNT is read-synchronised on the SAMD21 TC: request a read of the register
 * at offset 0x10 (COUNT) through READREQ, wait for it, then read. */
static inline uint16_t tc4_now(void)
{
  TC4->COUNT16.READREQ.reg = TC_READREQ_RREQ | TC_READREQ_ADDR(0x10);
  tc4_wait_sync();
  return TC4->COUNT16.COUNT.reg;
}

static inline void tc4_restart(void)
{
  TC4->COUNT16.CTRLBSET.reg = TC_CTRLBSET_CMD_RETRIGGER;
  tc4_wait_sync();
}

static void tc4_init(void)
{
  /* TC4 is a microsecond clock used only for the ultrasonic echo measurement.
   * It is restarted before the trigger pulse and can measure up to 10 ms. */
  PM->APBCMASK.reg |= PM_APBCMASK_TC4;

  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_CLKEN | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_ID(GCM_TC4_TC5);
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) { }

  TC4->COUNT16.CTRLA.reg = TC_CTRLA_SWRST;
  while (TC4->COUNT16.CTRLA.reg & TC_CTRLA_SWRST) { }

  TC4->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 |
                           TC_CTRLA_WAVEGEN_NFRQ |
                           TC_CTRLA_PRESCALER_DIV16;       /* 48 MHz / 16 = 3 MHz */
  tc4_wait_sync();
  TC4->COUNT16.CTRLA.reg |= TC_CTRLA_ENABLE;
  tc4_wait_sync();
}

/* ---------------------------------------------------------------------
 * TC3: 100 ms sample timer, 8-bit mode, runs in STANDBY
 *   OVF  (every 100 ms)         -> trigger the sensor, flag the main loop
 *   MC0  (warm-up before OVF)   -> switch the sensor supply on
 * --------------------------------------------------------------------- */
static inline void tc3_wait_sync(void)
{
  while (TC3->COUNT8.STATUS.reg & TC_STATUS_SYNCBUSY) { }
}

static void tc3_init(void)
{
  /* TC3 is the slow 100 ms system clock. It keeps running while the CPU sleeps
   * and sets a flag at each measurement interval. */
  PM->APBCMASK.reg |= PM_APBCMASK_TC3;

  /* Own clock generator so the core's clock setup is left alone. */
#if TICK_CLK_XOSC32K
  SYSCTRL->XOSC32K.bit.RUNSTDBY = 1;                 /* crystal keeps running in standby */
  const uint32_t src = GCLK_GENCTRL_SRC_XOSC32K;
#else
  const uint32_t src = GCLK_GENCTRL_SRC_OSCULP32K;
#endif
  GCLK->GENDIV.reg = GCLK_GENDIV_ID(TICK_GCLK_GEN) | GCLK_GENDIV_DIV(1);
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) { }
  GCLK->GENCTRL.reg = GCLK_GENCTRL_ID(TICK_GCLK_GEN) | src |
                      GCLK_GENCTRL_GENEN | GCLK_GENCTRL_RUNSTDBY;
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) { }

  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_CLKEN | GCLK_CLKCTRL_GEN(TICK_GCLK_GEN) |
                      GCLK_CLKCTRL_ID(GCM_TCC2_TC3);
  while (GCLK->STATUS.reg & GCLK_STATUS_SYNCBUSY) { }

  TC3->COUNT8.CTRLA.reg = TC_CTRLA_SWRST;
  while (TC3->COUNT8.CTRLA.reg & TC_CTRLA_SWRST) { }

  TC3->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 |
                          TC_CTRLA_WAVEGEN_NFRQ |
                          TC_CTRLA_PRESCALER_DIV16 |     /* 32768 / 16 = 2048 Hz */
                          TC_CTRLA_RUNSTDBY;
  tc3_wait_sync();

  TC3->COUNT8.PER.reg = (uint8_t)(TICK_COUNTS - 1);      /* OVF every TICK_COUNTS counts */
  tc3_wait_sync();

  uint8_t inten = TC_INTENSET_OVF;
#if SENSOR_POWER_GATING
  TC3->COUNT8.CC[0].reg = (uint8_t)(TICK_COUNTS - SENSOR_WARMUP_COUNTS);
  tc3_wait_sync();
  inten |= TC_INTENSET_MC0;
#endif
  TC3->COUNT8.INTFLAG.reg  = TC_INTFLAG_OVF | TC_INTFLAG_MC0;   /* clear stale flags */
  TC3->COUNT8.INTENSET.reg = inten;

  NVIC_DisableIRQ(TC3_IRQn);
  NVIC_ClearPendingIRQ(TC3_IRQn);
  NVIC_SetPriority(TC3_IRQn, 0);
  NVIC_EnableIRQ(TC3_IRQn);
  /* The counter is enabled in hal_start_sampling(). */
}

void hal_sensor_power(bool on)
{
#if SENSOR_POWER_GATING
  gpio_write(&s_sensorPwr, on ? SENSOR_PWR_ON_LEVEL : SENSOR_PWR_OFF_LEVEL);
#else
  (void)on;
#endif
}

/* 12 us trigger pulse; the time base is TC4, restarted here so that TC4 = 0
 * marks the start of the trigger. The main loop uses the same time base for
 * the 10 ms echo timeout. */
static inline void sensor_trigger(void)
{
  tc4_restart();
  gpio_write(&s_trig, true);
  while (tc4_now() < TRIG_PULSE_TICKS) { }
  gpio_write(&s_trig, false);
}

/* ISR: as short as possible - ~15 us. Never touches the filter or the
 * state machine. */
void TC3_Handler(void)
{
  /* This interrupt performs only short timing work. The main loop performs
   * sensor conversion, filtering and state-machine logic without ISR delays. */
  const uint8_t flags = TC3->COUNT8.INTFLAG.reg;

  if (flags & TC_INTFLAG_MC0) {
    TC3->COUNT8.INTFLAG.reg = TC_INTFLAG_MC0;
    hal_sensor_power(true);
  }
  if (flags & TC_INTFLAG_OVF) {
    TC3->COUNT8.INTFLAG.reg = TC_INTFLAG_OVF;
    s_tick = s_tick + 1;
    sensor_trigger();
    if (s_sampleDue) {
      s_overruns++;
    }
    s_sampleDue = true;
  }
}

/* ---------------------------------------------------------------------
 * Public API
 * --------------------------------------------------------------------- */
void hal_init(void)
{
  s_trig      = pin_from_arduino(PIN_TRIG);
  s_echo      = pin_from_arduino(PIN_ECHO);
  s_valveIn   = pin_from_arduino(PIN_VALVE_IN);
  s_valveOut  = pin_from_arduino(PIN_VALVE_OUT);
  s_buzzer    = pin_from_arduino(PIN_BUZZER);
  s_sensorPwr = pin_from_arduino(PIN_SENSOR_PWR);

  /* 1. Outputs first, straight into the safe state: valves closed, buzzer off */
  gpio_cfg_output(&s_valveIn,  RELAY_INACTIVE_LEVEL);
  gpio_cfg_output(&s_valveOut, RELAY_INACTIVE_LEVEL);
  gpio_cfg_output(&s_buzzer,   BUZZER_OFF_LEVEL);
  gpio_cfg_output(&s_trig,     false);
#if SENSOR_POWER_GATING
  gpio_cfg_output(&s_sensorPwr, SENSOR_PWR_OFF_LEVEL);
#endif
  gpio_cfg_input_pulldown(&s_echo);

  /* 2. Energy: Wi-Fi module in reset, USB detached, unused clocks off */
#if HOLD_WIFI_IN_RESET
 #if defined(NINA_RESETN)
  pinMode(NINA_RESETN, OUTPUT);
  digitalWrite(NINA_RESETN, LOW);                    /* active-low reset */
 #else
  #warning "NINA_RESETN not defined in this board variant - Wi-Fi module is NOT held in reset"
 #endif
#endif

#if !DEBUG_SERIAL && defined(USBCON)
  USBDevice.detach();                                /* host sees a disconnect instead of a dead port */
#endif

#if DISABLE_UNUSED_PERIPHS
  PM->APBCMASK.reg &= ~(PM_APBCMASK_ADC  | PM_APBCMASK_DAC  | PM_APBCMASK_AC |
                        PM_APBCMASK_PTC  | PM_APBCMASK_I2S  |
                        PM_APBCMASK_TCC0 | PM_APBCMASK_TCC1 | PM_APBCMASK_TCC2 |
                        PM_APBCMASK_TC5);
#endif

  /* 3. Sleep configuration: IDLE level 0 = stop the CPU only (conservative) */
  PM->SLEEP.reg = 0;

  /* 4. Timers */
  tc4_init();
  tc3_init();
}

void hal_start_sampling(void)
{
  hal_sensor_power(true);                            /* >= one full period of warm-up before the first trigger */
  TC3->COUNT8.CTRLA.reg |= TC_CTRLA_ENABLE;
  tc3_wait_sync();
}

bool hal_take_sample_flag(void)
{
  __disable_irq();
  const bool due = s_sampleDue;
  s_sampleDue = false;
  __enable_irq();
  return due;
}

uint32_t hal_tick(void)     { return s_tick; }
uint8_t  hal_overruns(void) { return s_overruns; }

bool hal_sensor_read_mm(uint16_t *distance_mm)
{
  /* Echo must still be low: the pulse cannot start before the 40 kHz burst
   * is sent. High already = we started late or the sensor is stuck. */
  if (gpio_read(&s_echo)) {
    return false;
  }

  /* Wait until the echo pin rises. This marks the start of the echo pulse.
   * If 10 ms passes first, the measurement is invalid. */
  while (!gpio_read(&s_echo)) {                      /* wait for rising edge */
    if (tc4_now() >= ECHO_TIMEOUT_TICKS) {
      return false;
    }
  }
  const uint16_t tRise = tc4_now();

  /* Wait until the echo pin falls. The pulse width is the echo travel time. */
  while (gpio_read(&s_echo)) {                       /* wait for falling edge */
    if (tc4_now() >= ECHO_TIMEOUT_TICKS) {
      return false;
    }
  }
  const uint16_t tFall = tc4_now();

  const uint32_t ticks = (uint16_t)(tFall - tRise);
  /* mm = echo_us * v[m/s] / 2000, echo_us = ticks / ECHO_TICKS_PER_US (rounded) */
  const uint32_t div = 2000UL * ECHO_TICKS_PER_US;
  *distance_mm = (uint16_t)((ticks * SOUND_SPEED_M_S + div / 2) / div);
  return true;
}

void hal_outputs_apply(bool valveInOpen, bool valveOutOpen, bool buzzerOn)
{
  if (valveInOpen && valveOutOpen) {                 /* F2 backstop: never both open */
    valveInOpen = false;
    valveOutOpen = false;
  }
  /* Close first, then open, so a switch-over never has both energised */
  if (!valveOutOpen) {
    relay_drive(&s_valveOut, false);
  }
  if (!valveInOpen) {
    relay_drive(&s_valveIn, false);
  }
  if (valveOutOpen) {
    relay_drive(&s_valveOut, true);
  }
  if (valveInOpen) {
    relay_drive(&s_valveIn, true);
  }

  gpio_write(&s_buzzer, buzzerOn ? BUZZER_ON_LEVEL : BUZZER_OFF_LEVEL);
}

void hal_set_wifi_active(bool active) { s_wifiActive = active; }

void hal_sleep(void)
{
  /* Interrupts masked while deciding: if the timer ISR fired just before,
   * the flag is already set and we skip sleeping. A pending interrupt still
   * wakes WFI even with PRIMASK set, and its ISR runs at __enable_irq(). */
  __disable_irq();
  if (!s_sampleDue) {
    if (HAL_DEEP_SLEEP_ENABLED && !s_wifiActive) {
      SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;             /* STANDBY */
    } else {
      SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;            /* IDLE */
    }
    __DSB();
    __WFI();
  }
  __enable_irq();
}
