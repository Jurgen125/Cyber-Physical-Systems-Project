/*
 * pump.c - one pump in two directions with an H-bridge of 4 MOSFETs
 *
 *   IN1 = P-channel left    IN3 = P-channel right    (high side)
 *   IN2 = N-channel left    IN4 = N-channel right    (low side)
 *
 *   FILL  : IN1 + IN4 on  -> current from left to right through the pump
 *   DRAIN : IN3 + IN2 on  -> current from right to left through the pump
 *   STOP  : all off
 *
 * Safety rules in this file:
 *   1. P and N of the same side are NEVER on together (short circuit).
 *   2. When we change something, we first switch EVERYTHING off, then the
 *      N-channel (low side) on, then the P-channel (high side) on.
 *   3. Turning around (FILL -> DRAIN or DRAIN -> FILL) always goes through
 *      STOP for one cycle of 100 ms. That gives the MOSFETs time to switch
 *      off and the pump time to slow down.
 */
#include "config.h"
#include "gpio.h"
#include "statemachine.h"
#include "pump.h"

static int direction = PUMP_STOP;      /* what the pump is doing now */

/* pin level that switches a P or N MOSFET on or off */
static int p_level(int on)
{
  if (on) {
    return HB_P_ON_LEVEL;
  }
  return !HB_P_ON_LEVEL;
}

static int n_level(int on)
{
  if (on) {
    return HB_N_ON_LEVEL;
  }
  return !HB_N_ON_LEVEL;
}

static void all_off(void)
{
  gpio_write(HB_IN1_PORT, HB_IN1_BIT, p_level(0));
  gpio_write(HB_IN3_PORT, HB_IN3_BIT, p_level(0));
  gpio_write(HB_IN2_PORT, HB_IN2_BIT, n_level(0));
  gpio_write(HB_IN4_PORT, HB_IN4_BIT, n_level(0));
}

/* Switch the 4 MOSFETs. 1 = on, 0 = off. */
static void set_mosfets(int left_p, int left_n, int right_p, int right_n)
{
  /* rule 1: never P and N of one side together */
  if ((left_p && left_n) || (right_p && right_n)) {
    all_off();
    return;
  }

  /* rule 2: first everything off ... */
  all_off();

  /* ... then the low side ... */
  gpio_write(HB_IN2_PORT, HB_IN2_BIT, n_level(left_n));
  gpio_write(HB_IN4_PORT, HB_IN4_BIT, n_level(right_n));

  /* ... and then the high side */
  gpio_write(HB_IN1_PORT, HB_IN1_BIT, p_level(left_p));
  gpio_write(HB_IN3_PORT, HB_IN3_BIT, p_level(right_p));
}

void pump_init(void)
{
  /* every pin starts in the OFF level before it becomes an output */
  gpio_make_output(HB_IN1_PORT, HB_IN1_BIT, p_level(0));
  gpio_make_output(HB_IN3_PORT, HB_IN3_BIT, p_level(0));
  gpio_make_output(HB_IN2_PORT, HB_IN2_BIT, n_level(0));
  gpio_make_output(HB_IN4_PORT, HB_IN4_BIT, n_level(0));
  direction = PUMP_STOP;
}

void pump_update(int wanted)
{
  int fill_left_to_right;

  if (wanted == direction) {
    return;                          /* nothing changes */
  }

  /* rule 3: turning around -> first one cycle STOP */
  if (direction != PUMP_STOP && wanted != PUMP_STOP) {
    all_off();
    direction = PUMP_STOP;
    return;                          /* next cycle we start the other way */
  }

  /* which way the current must go for FILL (can be swapped in config.h) */
  fill_left_to_right = 1;
  if (PUMP_SWAP_DIRECTION) {
    fill_left_to_right = 0;
  }

  if (wanted == PUMP_STOP) {
    all_off();
  } else if ((wanted == PUMP_FILL && fill_left_to_right) ||
             (wanted == PUMP_DRAIN && !fill_left_to_right)) {
    set_mosfets(1, 0, 0, 1);         /* left P + right N: left -> right */
  } else {
    set_mosfets(0, 1, 1, 0);         /* right P + left N: right -> left */
  }
  direction = wanted;
}

int pump_get_direction(void)
{
  return direction;
}
