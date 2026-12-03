/*
 * gpio.h - switch pins on and off directly with the PORT registers
 *
 * port = PORT_A or PORT_B (see config.h), bit = pin number inside that port.
 */
#ifndef GPIO_H
#define GPIO_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Make a pin an output. The level is set BEFORE the pin becomes an output,
 * so the pin never shows the wrong level for a moment. */
void gpio_make_output(int port, int bit, int start_level);

/* Make a pin an input with the internal pull-down resistor on. */
void gpio_make_input_pulldown(int port, int bit);

/* Give a pin to a peripheral instead of normal GPIO (multiplexer).
 * function 0 = A (EIC), 1 = B, 2 = C, ... */
void gpio_set_peripheral(int port, int bit, int function);

/* Write 1 (high) or 0 (low) to an output pin. */
void gpio_write(int port, int bit, int level);

/* Read an input pin: true = high. */
bool gpio_read(int port, int bit);

#ifdef __cplusplus
}
#endif

#endif /* GPIO_H */
