# FlowState - register map (bare-metal part)

MCU: ATSAMD21G18A (Arduino MKR WiFi 1010). Register and field names follow the
Microchip SAMD21 datasheet and the CMSIS header of the Arduino SAMD core.
GPIO, timers, the external interrupt and sleep are all set up with registers
(no `pinMode`, `digitalWrite`, `attachInterrupt`). Only Wi-Fi uses a library
(WiFiNINA). Fill in the last column with measurements from the hardware.

## 1. Pins (PORT)

| Function | Arduino pin | SAMD21 pin | config.h | Direction |
|---|---|---|---|---|
| HC-SR04 TRIG | D1 | PA23 | `TRIG_PORT/BIT` | output, start low |
| HC-SR04 ECHO | D2 | PA10 (EXTINT10) | `ECHO_PORT/BIT` | input, pull-down, PMUX A (EIC) |
| Buzzer | D5 | PB11 | `BUZZER_PORT/BIT` | output, start off |
| H-bridge IN1 (P-channel left) | D3 | PA11 | `HB_IN1_*` | output, start off |
| H-bridge IN2 (N-channel left) | D4 | PB10 | `HB_IN2_*` | output, start off |
| H-bridge IN3 (P-channel right) | D7 | PA21 | `HB_IN3_*` | output, start off |
| H-bridge IN4 (N-channel right) | D0 | PA22 | `HB_IN4_*` | output, start off |

| Register | Value | Why (gpio.c) | Verified by |
|---|---|---|---|
| `PORT->Group[g].PINCFG[n]` | `0` | plain output: no mux, no pull | |
| `PORT->Group[g].OUTSET / OUTCLR` | safe level written **before** `DIRSET` | pump and buzzer off from the first instant, no glitch | logic analyser at reset |
| `PORT->Group[g].DIRSET` | outputs | pin becomes output | |
| `PORT->Group[g].DIRCLR` + `OUTCLR` + `PINCFG = INEN \| PULLEN` | echo | input with pull-down (OUT = 0 selects pull-down) | |
| `PORT->Group[g].PMUX[n/2]` + `PINCFG.PMUXEN` | function A on PA10 | echo pin goes to the EIC | |
| `PORT->Group[g].IN` | read | `gpio_read()` | |

H-bridge safety (pump.c): the P and N MOSFET on the same side are never on
together. Switching order is: all off, then the N side, then the P side.
A change of direction (fill <-> drain) always goes through STOP for one
100 ms cycle. FILL = IN1 + IN4, DRAIN = IN3 + IN2 (swap with
`PUMP_SWAP_DIRECTION`). The "on" level of the P and N inputs is set with
`HB_P_ON_LEVEL` / `HB_N_ON_LEVEL` (see README, hardware notes).

## 2. Cycle timer TC3 (8-bit) - the 100 ms interrupt

| Register | Field / value | Why | Verified by |
|---|---|---|---|
| `PM->APBCMASK` | `TC3 = 1` | bus clock for TC3 | |
| `SYSCTRL->XOSC32K` | `RUNSTDBY = 1` | 32.768 kHz crystal keeps running in sleep | |
| `GCLK->GENDIV` | `ID = 4`, `DIV = 1` | own generator, generators 0-3 of the core untouched | |
| `GCLK->GENCTRL` | `ID = 4`, `SRC = XOSC32K`, `GENEN`, `RUNSTDBY` | generator 4 = 32.768 kHz | |
| `GCLK->CLKCTRL` | `ID = TCC2_TC3`, `GEN = 4`, `CLKEN` | generator 4 -> TC3 | |
| `TC3->COUNT8.CTRLA` | `MODE = COUNT8`, `WAVEGEN = NFRQ`, `PRESCALER = DIV16`, `RUNSTDBY` | 32768 / 16 = 2048 Hz | |
| `TC3->COUNT8.PER` | `TICK_COUNTS - 1 = 204` | 205 counts = 100.1 ms | scope: period on TRIG |
| `TC3->COUNT8.INTENSET` | `OVF` | interrupt at every overflow | |
| `TC3->COUNT8.INTFLAG` | write 1 to clear | cleared first thing in `TC3_Handler` | |
| `NVIC` | `TC3_IRQn`, priority 1 | below the echo interrupt | |

`TC3_Handler` runs the whole cycle (`cycle_run()` in cycle.c):
read the last echo -> range check -> filter (median 5 + average 4) ->
state machine -> H-bridge + buzzer -> start the next measurement.
Then it sets a flag that wakes the main loop for communication.

## 3. Stopwatch TC4 (16-bit) - echo timing

| Register | Field / value | Why | Verified by |
|---|---|---|---|
| `PM->APBCMASK` | `TC4 = 1` | bus clock | |
| `GCLK->CLKCTRL` | `ID = TC4_TC5`, `GEN = GCLK0`, `CLKEN` | 48 MHz | |
| `TC4->COUNT16.CTRLA` | `MODE = COUNT16`, `PRESCALER = DIV16`, `ENABLE` | 3 MHz = 0.333 us per tick, wraps after 21.8 ms | |
| `TC4->COUNT16.CTRLBSET` | `CMD = RETRIGGER` | restart at 0 just before the TRIG pulse | |
| `TC4->COUNT16.READREQ` | `RREQ`, `ADDR = 0x10` | synchronised read of COUNT | |
| `TC4->COUNT16.COUNT` | read | trigger width and echo edge timestamps | |

## 4. External interrupt EIC - echo edges

| Register | Value | Why | Verified by |
|---|---|---|---|
| `PM->APBAMASK` | `EIC = 1` | bus clock | |
| `GCLK->CLKCTRL` | `ID = EIC`, `GEN = GCLK0`, `CLKEN` | edge detection clock | |
| `EIC->CONFIG[1]` | `SENSE2 = BOTH` (line 10 = config 1, slot 2) | rising and falling edge | |
| `EIC->INTENSET` | bit 10 | interrupt for the echo line | |
| `EIC->INTFLAG` | write 1 to clear | in `EIC_Handler` | |
| `EIC->CTRL` | `ENABLE` | | |
| `NVIC` | `EIC_IRQn`, priority 0 | highest: exact timestamps | |

`EIC_Handler` stores the TC4 time of the rising and the falling edge.
Distance in mm = ticks x 343 / (2000 x 3). No falling edge within 10 ms
(30000 ticks) = invalid reading. 3 invalid readings in a row -> FAULT.

## 5. Sleep and power

| Register | Value | Why | Verified by |
|---|---|---|---|
| `PM->APBCMASK` | clear `ADC, DAC, AC, PTC, I2S, TCC0-2, TC5` | unused peripherals off | current measurement |
| `PM->SLEEP` | `0` | IDLE 0: only the CPU stops | |
| `SCB->SCR.SLEEPDEEP` | `0` | `WFI` = IDLE (Wi-Fi on or USB serial on) | |
| `SCB->SCR.SLEEPDEEP` | `1` | `WFI` = STANDBY (only when `DEBUG_SERIAL = 0` and Wi-Fi off) | |

The main loop ends with `power_sleep()`: the CPU sleeps until the next
interrupt (TC3 every 100 ms, EIC on echo edges). `WiFi.lowPowerMode()` lets
the NINA Wi-Fi module sleep between DTIM beacons.
With `DEBUG_SERIAL = 0` the USB port is detached (`USBDevice.detach()`).

## 6. Measurements for the report

| Item | How |
|---|---|
| Cycle period | scope on TRIG, expect 100.1 ms |
| Trigger width | scope on TRIG, expect about 12 us |
| H-bridge dead time | logic analyser on IN1-IN4 while switching fill -> drain: STOP for 100 ms |
| Current | multimeter in series with the supply: Wi-Fi on / low power / off |
| Fault | unplug ECHO: FAULT after 3 cycles (300 ms), pump off |
