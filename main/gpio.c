/*
 * gpio.c - switch pins on and off directly with the PORT registers
 *
 * Registers we use (SAMD21 datasheet, chapter PORT):
 *   DIRSET / DIRCLR : make a pin output / input
 *   OUTSET / OUTCLR : make an output high / low
 *                     (for an input with pull enabled: OUT=0 means pull-down)
 *   IN              : read the level of the pin
 *   PINCFG[bit]     : INEN = input buffer on, PULLEN = pull resistor on,
 *                     PMUXEN = pin goes to a peripheral
 *   PMUX[bit/2]     : which peripheral (2 pins share one register: even pin
 *                     in the low 4 bits, odd pin in the high 4 bits)
 */
#include <Arduino.h>
#include "gpio.h"

void gpio_make_output(int port, int bit, int start_level)
{
  uint32_t mask = 1UL << bit;

  /* normal GPIO: no peripheral, no pull resistor, no input buffer */
  PORT->Group[port].PINCFG[bit].reg = 0;

  /* first the level ... */
  if (start_level) {
    PORT->Group[port].OUTSET.reg = mask;
  } else {
    PORT->Group[port].OUTCLR.reg = mask;
  }

  /* ... then make it an output */
  PORT->Group[port].DIRSET.reg = mask;
}

void gpio_make_input_pulldown(int port, int bit)
{
  uint32_t mask = 1UL << bit;

  PORT->Group[port].DIRCLR.reg = mask;      /* input                   */
  PORT->Group[port].OUTCLR.reg = mask;      /* OUT = 0 -> pull-DOWN    */
  PORT->Group[port].PINCFG[bit].reg = PORT_PINCFG_INEN | PORT_PINCFG_PULLEN;
}

void gpio_set_peripheral(int port, int bit, int function)
{
  int index = bit / 2;
  uint8_t value = PORT->Group[port].PMUX[index].reg;

  if ((bit % 2) == 0) {
    /* even pin: low 4 bits */
    value = (uint8_t)((value & 0xF0) | (function & 0x0F));
  } else {
    /* odd pin: high 4 bits */
    value = (uint8_t)((value & 0x0F) | ((function & 0x0F) << 4));
  }
  PORT->Group[port].PMUX[index].reg = value;

  /* keep the input buffer and pull-down, and switch the multiplexer on */
  PORT->Group[port].PINCFG[bit].reg |= PORT_PINCFG_PMUXEN;
}

void gpio_write(int port, int bit, int level)
{
  uint32_t mask = 1UL << bit;

  if (level) {
    PORT->Group[port].OUTSET.reg = mask;
  } else {
    PORT->Group[port].OUTCLR.reg = mask;
  }
}

bool gpio_read(int port, int bit)
{
  uint32_t mask = 1UL << bit;

  if (PORT->Group[port].IN.reg & mask) {
    return true;
  }
  return false;
}
