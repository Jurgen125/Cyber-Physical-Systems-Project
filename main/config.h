/*
 * FlowState - configuration
 * Arduino MKR WiFi 1010 (SAMD21G18A)
 *
 * Everything you are likely to change lives in this file.
 */
#ifndef FLOWSTATE_CONFIG_H
#define FLOWSTATE_CONFIG_H

/* ======================================================================
 * 1. BUILD OPTIONS
 * ====================================================================== */

/* DEBUG_SERIAL controls both USB output and the sleep mode:
 * 1 keeps USB and serial working. 0 detaches USB and allows deeper sleep.
 * DEBUG_PRINT_PERIOD_TICKS is counted in 100 ms samples. */

/* 1: print a CSV line over USB serial and sleep in IDLE (USB stays alive).
 * 0: USB detached, no serial, deepest sleep (STANDBY). Use 0 for energy
 *    measurements. With 0 you must DOUBLE-TAP the reset button to upload. */
#define DEBUG_SERIAL            1
#define DEBUG_PRINT_PERIOD_TICKS 5      /* print every 5th sample (2 Hz)   */

/* 1: Wi-Fi to the gateway (comms.cpp, see INTERFACE.md).
 * 0: no Wi-Fi at all, e.g. to measure the current without the radio. */
#define COMMS_ENABLED           1

/* 1: hold the NINA Wi-Fi module in reset (saves current when COMMS_ENABLED
 *    is 0). Must be 0 when COMMS_ENABLED is 1. */
#define HOLD_WIFI_IN_RESET      (!COMMS_ENABLED)

/* 1: switch off the APB clock of ADC, DAC, AC, PTC, I2S, TCC0-2 and TC5.
 *    Set to 0 (or re-enable the clock) if you later use analogRead(),
 *    analogWrite(), tone() or Servo. */
#define DISABLE_UNUSED_PERIPHS  1

/* ======================================================================
 * 2. PINS  (Arduino pin numbers; the code looks up port/bit itself)
 * Avoid D6 (on-board LED), D8-D10 (SPI), D11/D12 (I2C), D13/D14 (UART).
 * ====================================================================== */
#define PIN_TRIG        1       /* HC-SR04 trigger (output)                 */
#define PIN_ECHO        2       /* HC-SR04 echo (input) - 5 V echo needs a
                                   divider/level shifter, the MKR is 3.3 V  */
#define PIN_VALVE_IN    3       /* relay 1: inflow valve                    */
#define PIN_VALVE_OUT   4       /* relay 2: outflow valve                   */
#define PIN_BUZZER      5       /* alarm buzzer                             */

/* ======================================================================
 * 3. POLARITY
 * Safe state = relay NOT energised = valve closed. Add a pull-up (active-low
 * modules) or pull-down (active-high) resistor on each relay input so the
 * valves also stay closed while the MCU is in reset.
 * ====================================================================== */
#define RELAY_ACTIVE_LOW        1       /* 1: pin LOW energises the relay  */
#define BUZZER_ACTIVE_HIGH      1       /* 1: pin HIGH makes it sound (an
                                           active buzzer with its own driver) */

/* ======================================================================
 * 4. TANK GEOMETRY AND LEVEL THRESHOLDS  (all in mm of WATER HEIGHT)
 * level = SENSOR_TO_BOTTOM_MM - measured distance
 * ====================================================================== */
#define SENSOR_TO_BOTTOM_MM     250     /* sensor face to tank floor - MEASURE */
#define LEVEL_FULL_MM           200     /* water height that counts as 100 %   */

#define LEVEL_CRIT_LOW_MM       20      /* CRITICAL at <= 2 cm  */
#define LEVEL_WARN_LOW_MM       50      /* WARNING  at <  5 cm  */
#define LEVEL_WARN_HIGH_MM      150     /* WARNING  at > 15 cm  */
#define LEVEL_CRIT_HIGH_MM      180     /* CRITICAL at >= 18 cm */
#define LEVEL_HYST_MM           5       /* leave WARNING/CRITICAL only inside
                                           [WARN_LOW+5, WARN_HIGH-5] = 5.5..14.5 cm */

/* Readings outside this range are invalid (impossible value) */
#define RANGE_MIN_MM            20      /* HC-SR04 minimum range            */
#define RANGE_MAX_MM            (SENSOR_TO_BOTTOM_MM + 20)

/* ======================================================================
 * 5. TIMING
 * ====================================================================== */
#define SAMPLE_PERIOD_MS        100

/* Sample-period timer TC3: 8-bit mode, GCLK4 from a 32 kHz source,
 * prescaler 16 -> 2048 Hz -> 205 counts = 100.098 ms. Runs in STANDBY. */
#define TICK_CLK_XOSC32K        1       /* 1: crystal (accurate), 0: OSCULP32K
                                           (lower power, less accurate)     */
#define TICK_GCLK_GEN           4       /* free generator number            */
#define TICK_SRC_HZ             32768UL
#define TICK_TC_HZ              (TICK_SRC_HZ / 16UL)

/* Echo timing timer TC4: 16-bit, GCLK0 (48 MHz) / 16 = 3 MHz */
#define ECHO_TICKS_PER_US       3
#define ECHO_TIMEOUT_US         10000   /* no echo within 10 ms -> invalid  */
#define TRIG_PULSE_US           12      /* HC-SR04 needs >= 10 us           */
#define SOUND_SPEED_M_S         343     /* at 20 degC (+-0.17 %/degC)       */

/* ======================================================================
 * 6. STATE MACHINE
 * ====================================================================== */
#define FAULT_ENTER_COUNT       3       /* consecutive invalid readings     */
#define FAULT_EXIT_COUNT        3       /* consecutive valid readings       */

/* Alarm buzzer pattern: beeps instead of a continuous tone (saves energy) */
#define BEEP_PERIOD_TICKS       10      /* 1 s                              */
#define BEEP_ON_TICKS           5       /* 0.5 s on                         */

/* ======================================================================
 * 7. COMMUNICATION WITH THE GATEWAY  (see INTERFACE.md)
 * Wi-Fi name, password and gateway IP live in secrets.h (not in git).
 * ====================================================================== */
#define GATEWAY_PORT            4210    /* UDP port on the gateway          */
#define STATUS_PERIOD_TICKS     10      /* status packet every 1 s          */
#define REPLY_WAIT_TICKS        3       /* look for the reply for 300 ms    */
#define WIFI_RETRY_TICKS        100     /* reconnect attempt every 10 s     */

#endif /* FLOWSTATE_CONFIG_H */
