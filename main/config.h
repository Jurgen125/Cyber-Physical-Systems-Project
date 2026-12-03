/*
 * config.h - all settings of FlowState in one place
 *
 * Board: Arduino MKR WiFi 1010 (SAMD21G18A, 48 MHz)
 * If you want to change a pin, a threshold or a time, you only change it here.
 */
#ifndef CONFIG_H
#define CONFIG_H

/* =========================================================================
 * 1. BUILD OPTIONS
 * ========================================================================= */

/* 1 = print a status line on the USB serial monitor every 0.5 s and accept
 *     test commands (type HELP in the serial monitor).
 * 0 = no USB serial at all (less current, use this for energy measurements). */
#define DEBUG_SERIAL        1

/* 1 = Wi-Fi + ThingSpeak on.
 * 0 = no Wi-Fi at all (the tank still works on its own, nice for measuring
 *     how much current the radio costs). */
#define COMMS_ENABLED       1

/* =========================================================================
 * 2. PINS
 *
 * We do NOT use pinMode() or digitalWrite(). We write the PORT registers of
 * the SAMD21 ourselves. For that we need the port (PORTA or PORTB) and the
 * bit number of every pin. From the MKR WiFi 1010 pinout:
 *
 *   Arduino pin:  D0    D1    D2    D3    D4    D5    D6    D7
 *   SAMD21 pin :  PA22  PA23  PA10  PA11  PB10  PB11  PA20  PA21
 *
 * Do not use D6 (on-board LED), D8-D10 (SPI), D11/D12 (I2C), D13/D14 (UART).
 * ========================================================================= */
#define PORT_A              0
#define PORT_B              1

/* Ultrasonic sensor HC-SR04.
 * The echo pin of the HC-SR04 gives 5 V and the MKR is a 3.3 V board, so the
 * echo goes through a level shifter or a voltage divider. */
#define TRIG_PORT           PORT_A      /* D1 -> HC-SR04 TRIG              */
#define TRIG_BIT            23
#define ECHO_PORT           PORT_A      /* D2 <- HC-SR04 ECHO              */
#define ECHO_BIT            10
#define ECHO_EXTINT         10          /* PA10 is external interrupt EXTINT[10] */

/* Buzzer (active buzzer: pin high = sound) */
#define BUZZER_PORT         PORT_B      /* D5 -> buzzer                    */
#define BUZZER_BIT          11

/* H-bridge with 4 MOSFETs that drives the pump in two directions.
 *
 *           +V (pump supply)
 *            |              |
 *   IN1 -> [P left]     [P right] <- IN3      (high side, P-channel)
 *            |              |
 *            +---( PUMP )---+
 *            |              |
 *   IN2 -> [N left]     [N right] <- IN4      (low side, N-channel)
 *            |              |
 *           GND            GND
 *
 *   FILL  (water INTO the tank glass)   : IN1 (P left)  + IN4 (N right) on
 *   DRAIN (water OUT of the tank glass) : IN3 (P right) + IN2 (N left)  on
 *   STOP                                : everything off
 *
 * NEVER switch on P and N of the same side together: that is a short circuit
 * from +V to GND. pump.c makes sure that can not happen. */
#define HB_IN1_PORT         PORT_A      /* D3 -> IN1, P-channel left       */
#define HB_IN1_BIT          11
#define HB_IN2_PORT         PORT_B      /* D4 -> IN2, N-channel left       */
#define HB_IN2_BIT          10
#define HB_IN3_PORT         PORT_A      /* D7 -> IN3, P-channel right      */
#define HB_IN3_BIT          21
#define HB_IN4_PORT         PORT_A      /* D0 -> IN4, N-channel right      */
#define HB_IN4_BIT          22

/* Which pin level switches a MOSFET ON? CHECK THIS ON YOUR CIRCUIT!
 *  - N-channel with its gate on the pin: HIGH = on                 -> 1
 *  - P-channel with an extra NPN/N-MOSFET driver that pulls the gate
 *    down when the pin is HIGH (needed when the pump supply is more
 *    than 3.3 V): HIGH = on                                        -> 1
 *  - P-channel with its gate directly on the pin (only possible if the
 *    pump supply is 3.3 V): LOW = on                               -> 0
 * Also put a pull-up on every P gate and a pull-down on every N gate, so all
 * MOSFETs are off while the board resets or boots. */
#define HB_P_ON_LEVEL       1
#define HB_N_ON_LEVEL       1

/* Set to 1 if the pump turns the wrong way (FILL empties the tank). */
#define PUMP_SWAP_DIRECTION 0

/* =========================================================================
 * 3. TANK AND LEVELS  (everything in millimetres of water height)
 *    water level = sensor height - measured distance
 * ========================================================================= */
/* Sensor height = distance from the sensor face to the tank floor.
 * This is only the start value: the operator can change it in the HMI
 * (command 6). After a restart the Arduino uses this value again. */
#define SENSOR_TO_BOTTOM_MM 250
#define SENSOR_HEIGHT_MIN_MM 100        /* HMI may set 10 cm ...            */
#define SENSOR_HEIGHT_MAX_MM 1000       /* ... up to 100 cm                 */
#define LEVEL_FULL_MM       200         /* this water height is 100 %       */

#define LEVEL_CRIT_LOW_MM   20          /* CRITICAL at <= 2 cm              */
#define LEVEL_WARN_LOW_MM   50          /* WARNING  at <  5 cm              */
#define LEVEL_WARN_HIGH_MM  150         /* WARNING  at > 15 cm              */
#define LEVEL_CRIT_HIGH_MM  180         /* CRITICAL at >= 18 cm             */
#define LEVEL_HYST_MM       5           /* back to NORMAL only between
                                           5.5 cm and 14.5 cm               */

/* Distances outside this range are impossible, so the reading is invalid */
#define RANGE_MIN_MM        20          /* HC-SR04 can not see closer       */
#define RANGE_EXTRA_MM      20          /* max = sensor height + 2 cm       */

/* =========================================================================
 * 4. TIMING
 * ========================================================================= */
#define SAMPLE_PERIOD_MS    100         /* the whole cycle runs every 100 ms */

/* TC3 makes the 100 ms interrupt. Its clock is the 32.768 kHz crystal
 * divided by 16 = 2048 Hz, so 205 counts = 100.1 ms. This clock keeps running
 * when the processor sleeps. */
#define TICK_GCLK_GEN       4           /* clock generator 4 is free        */
#define TICK_COUNTS         205

/* TC4 is a stopwatch for the echo pulse: 48 MHz / 16 = 3 MHz = 3 counts/us */
#define ECHO_TICKS_PER_US   3
#define ECHO_TIMEOUT_US     10000       /* echo longer than 10 ms = invalid  */
#define TRIG_PULSE_US       12          /* HC-SR04 needs at least 10 us      */
#define SOUND_SPEED_M_S     343         /* at 20 degrees C                   */

/* State machine */
#define FAULT_ENTER_COUNT   3           /* 3 bad readings in a row  -> FAULT */
#define FAULT_EXIT_COUNT    3           /* 3 good readings in a row -> leave */

/* Buzzer beeps: 0.5 s on, 0.5 s off (saves energy, still loud) */
#define BEEP_PERIOD_TICKS   10
#define BEEP_ON_TICKS       5

/* =========================================================================
 * 5. THINGSPEAK  (keys and Wi-Fi password are in secrets.h, not in git)
 *    All times are counted in 100 ms ticks: 10 ticks = 1 second.
 * ========================================================================= */
#define THINGSPEAK_HOST     "api.thingspeak.com"
#define THINGSPEAK_PORT     80          /* plain HTTP: short connection time */

/* ThingSpeak accepts at most 1 update per channel:
 *   free license : every 15 s
 *   paid license : every 1 s  (faster is not possible, also not paid)
 * We use the paid license: status every 1 s (requirement). Set this to 0
 * for a free account (also paidLicense in hmi/plugin.js). */
#define THINGSPEAK_PAID     1

#if THINGSPEAK_PAID
 #define UPLOAD_PERIOD_TICKS 10         /* send the status every 1 s         */
 #define COMMAND_POLL_TICKS  10         /* read the command every 1 s        */
#else
 #define UPLOAD_PERIOD_TICKS 150        /* send the status every 15 s        */
 #define COMMAND_POLL_TICKS  30         /* read the command every 3 s        */
#endif

#define HTTP_TIMEOUT_TICKS  50          /* no answer in 5 s -> give up       */
#define WIFI_RETRY_TICKS    100         /* try to reconnect every 10 s       */

#endif /* CONFIG_H */
