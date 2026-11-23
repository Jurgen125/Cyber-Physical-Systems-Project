# FlowState - register map (bare-metal part)

MCU: ATSAMD21G18A (Arduino MKR WiFi 1010). Register and field names follow the
Microchip datasheet and the CMSIS header used by the Arduino SAMD core.
This document describes the values configured by `main/hal.cpp` and
`main/config.h`. Fill in the last column with measurements from the hardware.

## 1. Sample timer TC3 (8-bit mode) and its ISR

| Register | Field / value | Why | Verified by |
|---|---|---|---|
| `SYSCTRL->XOSC32K` | `RUNSTDBY = 1` | 32.768 kHz crystal keeps running in STANDBY so the timer can wake the CPU | |
| `GCLK->GENDIV` | `ID = 4`, `DIV = 1` | Own clock generator, no division (core's generators 0-3 untouched) | |
| `GCLK->GENCTRL` | `ID = 4`, `SRC = XOSC32K`, `GENEN`, `RUNSTDBY` | Generator 4 = 32.768 kHz, keeps running in STANDBY | |
| `GCLK->CLKCTRL` | `ID = TCC2_TC3`, `GEN = 4`, `CLKEN` | Route generator 4 to TC3 | |
| `PM->APBCMASK` | `TC3 = 1` | Bus clock for TC3 | |
| `TC3->COUNT8.CTRLA` | `MODE = COUNT8` | Smallest counter that fits: 8 bit | |
| | `WAVEGEN = NFRQ` | Normal operation, no waveform output | |
| | `PRESCALER = DIV16` | 32768 / 16 = 2048 Hz (0.488 ms per count) | |
| | `RUNSTDBY = 1` | Timer keeps counting in STANDBY | |
| `TC3->COUNT8.PER` | `204` | Counter TOP: 205 counts = 100.098 ms (+0.098 % vs 100 ms) | scope: period on TRIG pin |
| `TC3->COUNT8.CC[0]` | `205 - 21 = 184` | MC0 fires 21 counts (10.25 ms) before the overflow: sensor warm-up lead | scope: sensor VCC vs TRIG |
| `TC3->COUNT8.INTENSET` | `OVF`; `MC0` only if `SENSOR_POWER_GATING = 1` | OVF = 100 ms tick, MC0 = sensor power on | |
| `TC3->COUNT8.INTFLAG` | write 1 to clear | Cleared at the start of the ISR section handling it | |
| `NVIC` | `TC3_IRQn` priority 0, enabled | ISR name `TC3_Handler` | |
| `TC3->COUNT8.CTRLA` | `ENABLE = 1` | Started in `hal_start_sampling()` | |

At every overflow, the ISR increments the tick counter, sends the 12 us
HC-SR04 trigger pulse and sets `s_sampleDue`. If the main loop has not handled
the previous sample, it increments the overruns counter.
If sensor power gating is enabled, MC0 turns the sensor supply on for the
10 ms warm-up period before the next overflow.

## 2. Echo timestamp timer TC4 (16-bit)

| Register | Field / value | Why | Verified by |
|---|---|---|---|
| `PM->APBCMASK` | `TC4 = 1` | Enables the TC4 bus clock | |
| `GCLK->CLKCTRL` | `ID = TC4_TC5`, `GEN = GCLK0`, `CLKEN` | 48 MHz main clock | |
| `TC4->COUNT16.CTRLA` | `MODE = COUNT16`, `WAVEGEN = NFRQ`, `PRESCALER = DIV16` | 48 MHz / 16 = 3 MHz = 0.333 us per tick; 16 bit wraps after 21.8 ms, longer than the 10 ms timeout | |
| `TC4->COUNT16.CTRLBSET` | `CMD = RETRIGGER` | Restart count at 0 at the start of the trigger pulse | |
| `TC4->COUNT16.READREQ` | `RREQ = 1`, `ADDR = 0x10` (COUNT) | COUNT is read-synchronised on the SAMD21 TC: request the read, wait for `SYNCBUSY` to clear, then read COUNT | |
| `TC4->COUNT16.COUNT` | read | Timestamp for trigger width, echo rise, echo fall, timeout | scope: echo width vs reported mm |

TC4 is also used to verify the 12 us trigger pulse. The echo reader waits for
the rising edge, records its timestamp, waits for the falling edge and records
that timestamp. The echo pulse width is converted to millimetres using the
configured speed of sound and a 2000 divisor for the two-way travel calculation.
An echo already high at the start or a timeout after 10 ms makes the reading
invalid.

## 3. GPIO (PORT)

| Register | Value | Why | Verified by |
|---|---|---|---|
| `PORT->Group[g].PINCFG[n]` | `0` (outputs) | Plain GPIO: no mux, no pull, input buffer off | |
| | `INEN \| PULLEN` (echo) | Input buffer on; with `OUT = 0` the pull is a pull-down | |
| `PORT->Group[g].OUTSET / OUTCLR` | safe level loaded **before** `DIRSET` | Valves closed and buzzer off from the first instant, no glitch | logic analyser at reset |
| `PORT->Group[g].DIRSET / DIRCLR` | TRIG, relays, buzzer, sensor power = out; ECHO = in | Pin directions | |
| `PORT->Group[g].IN` | read | Echo level polling | |

Pin to port/bit is looked up from the core's `g_APinDescription[]` at start-up,
so changing a pin only needs a new Arduino pin number in `config.h`.
The configured Arduino pins are:

| Function | Arduino pin | Relay/power polarity |
|---|---:|---|
| Trigger | 1 | Output |
| Echo | 2 | Input with pull-down |
| Inflow valve | 3 | Active-low relay if `RELAY_ACTIVE_LOW = 1` |
| Outflow valve | 4 | Active-low relay if `RELAY_ACTIVE_LOW = 1` |
| Buzzer | 5 | Active-high buzzer if `BUZZER_ACTIVE_HIGH = 1` |
| Sensor power | 0 | Active-high switch if `SENSOR_PWR_ACTIVE_HIGH = 1` |

For safety, the output setup writes both valve pins inactive and the buzzer
inactive before setting pin directions. `hal_outputs_apply()` prevents both
valves from being open. It closes valves before changing from one valve to the
other, then opens the requested valve.

## 4. Sleep and power

| Register | Value | Why | Verified by |
|---|---|---|---|
| `SCB->SCR` | `SLEEPDEEP = 1` | `WFI` enters STANDBY (all clocks without RUNSTDBY stop) | current measurement |
| `SCB->SCR` | `SLEEPDEEP = 0` | `WFI` enters IDLE (used when `DEBUG_SERIAL = 1` or Wi-Fi active) | current measurement |
| `PM->SLEEP` | `0` | IDLE level 0: stop the CPU only (USB and SysTick keep working) | |
| `PM->APBCMASK` | clear `ADC, DAC, AC, PTC, I2S, TCC0-2, TC5` if `DISABLE_UNUSED_PERIPHS = 1` | Unused peripheral bus clocks off | |

With `DEBUG_SERIAL = 1`, the program always uses IDLE. With
`DEBUG_SERIAL = 0`, it uses STANDBY unless Wi-Fi has been marked active by
`hal_set_wifi_active(true)`. STANDBY is not used while the Wi-Fi module or web
server needs the CPU clock.

If `HOLD_WIFI_IN_RESET = 1` and `NINA_RESETN` is available, the board variant
name for the NINA reset pin is configured as an output and driven low. If the
symbol is not available, the source emits a compile-time warning and leaves the
Wi-Fi reset pin untouched.

If `DEBUG_SERIAL = 0` and `USBCON` is available, `USBDevice.detach()` is called
at startup. This deliberately makes the USB port unavailable so that low-power
operation can be used.

## 5. Measurement to record in the report

| Item | How |
|---|---|
| Sample period | Scope on TRIG, expect 100.098 ms |
| Trigger width | Scope on TRIG, expect about 12 us |
| ISR duration | Toggle-free: compare TRIG rising edge to ECHO rising edge, or add a debug pin |
| Average current | Multimeter in series with USB 5 V, `DEBUG_SERIAL = 0`, with and without sensor gating |
| Fault entry and recovery | Observe 3 invalid readings, then 3 valid readings in the serial CSV | |
| Valve interlock | Assert one or both valve commands and verify only one output can be high | |
