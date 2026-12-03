/*
 * statemachine.c - the brain of FlowState (see statemachine.h for the states)
 *
 * sm_update() is called every 100 ms from the timer interrupt (via cycle.c).
 * The sm_command_...() functions are called from the main loop when a command
 * arrives from ThingSpeak. cycle.c switches the interrupts off around those
 * calls, so the interrupt can never change the state halfway a command.
 */
#include "config.h"
#include "statemachine.h"

/* which critical limit is active */
#define SIDE_NONE  0
#define SIDE_LOW   1      /* tank almost empty -> FILL  */
#define SIDE_HIGH  2      /* tank almost full  -> DRAIN */

/* ---------------------------------------------------- all our variables */
static int state = STATE_STARTUP;
static int critical_side = SIDE_NONE;
static int level = 0;                 /* last filtered level in mm        */
static int good_in_a_row = 0;         /* valid readings in a row          */
static int bad_in_a_row = 0;          /* invalid readings in a row        */
static bool alarm_acked = false;      /* operator pressed "acknowledge"   */
static int operator_pump = PUMP_STOP; /* what the operator asked for      */

/* thresholds, can be changed from the dashboard (requirement F10) */
static int crit_low  = LEVEL_CRIT_LOW_MM;
static int warn_low  = LEVEL_WARN_LOW_MM;
static int warn_high = LEVEL_WARN_HIGH_MM;
static int crit_high = LEVEL_CRIT_HIGH_MM;

/* --------------------------------------------------------- helpers */

/* Is the level back in the safe band (5.5 - 14.5 cm)? */
static bool level_in_safe_band(int lvl)
{
  if (lvl >= warn_low + LEVEL_HYST_MM && lvl <= warn_high - LEVEL_HYST_MM) {
    return true;
  }
  return false;
}

/* Which state belongs to this level? (critical first: highest priority) */
static int state_for_level(int lvl)
{
  if (lvl >= crit_high || lvl <= crit_low) {
    return STATE_CRITICAL;
  }
  if (lvl < warn_low || lvl > warn_high) {
    return STATE_WARNING;
  }
  return STATE_NORMAL;
}

static void go_to_critical(void)
{
  state = STATE_CRITICAL;
  alarm_acked = false;            /* new alarm                         */
  operator_pump = PUMP_STOP;      /* the operator's wish is forgotten  */
  if (level >= crit_high) {
    critical_side = SIDE_HIGH;
  } else {
    critical_side = SIDE_LOW;
  }
}

static void go_to_fault(void)
{
  state = STATE_FAULT;
  alarm_acked = false;
  operator_pump = PUMP_STOP;
  critical_side = SIDE_NONE;
}

/* After STARTUP or FAULT: go to the state that matches the level */
static void go_to_level_state(void)
{
  int next = state_for_level(level);

  operator_pump = PUMP_STOP;
  alarm_acked = false;
  if (next == STATE_CRITICAL) {
    go_to_critical();
  } else {
    state = next;
  }
}

/* The normal level changes (only when the reading was valid) */
static void check_level(void)
{
  int next;

  if (state == STATE_NORMAL) {
    next = state_for_level(level);
    if (next == STATE_CRITICAL) {
      go_to_critical();
    } else if (next == STATE_WARNING) {
      state = STATE_WARNING;
    }
  } else if (state == STATE_WARNING) {
    if (state_for_level(level) == STATE_CRITICAL) {
      go_to_critical();
    } else if (level_in_safe_band(level)) {
      state = STATE_NORMAL;
    }
  } else if (state == STATE_CRITICAL) {
    /* High side: drain until the level is back in the safe band.
     * Low side : fill  until the level is back in the safe band.
     * In the safe band the pump stops, and as soon as the operator has
     * acknowledged the alarm, control goes back to the operator (F8). */
    if (level >= crit_high) {
      critical_side = SIDE_HIGH;
    } else if (level <= crit_low) {
      critical_side = SIDE_LOW;
    } else if (level_in_safe_band(level)) {
      critical_side = SIDE_NONE;
    }

    if (level_in_safe_band(level) && alarm_acked) {
      state = STATE_NORMAL;
      critical_side = SIDE_NONE;
      operator_pump = PUMP_STOP;
    }
  }
}

/* --------------------------------------------------------- public */

void sm_init(void)
{
  state = STATE_STARTUP;          /* pump off until 3 good readings */
  critical_side = SIDE_NONE;
  level = 0;
  good_in_a_row = 0;
  bad_in_a_row = 0;
  alarm_acked = false;
  operator_pump = PUMP_STOP;
}

void sm_update(bool valid, int level_mm)
{
  /* 1. count good and bad readings */
  if (valid) {
    level = level_mm;
    if (good_in_a_row < 1000) {
      good_in_a_row++;
    }
    bad_in_a_row = 0;
  } else {
    if (bad_in_a_row < 1000) {
      bad_in_a_row++;
    }
    good_in_a_row = 0;
  }

  /* 2. change state */
  if (state == STATE_STARTUP || state == STATE_FAULT) {
    /* wait for 3 good readings in a row (F9 / power-up requirement) */
    if (good_in_a_row >= FAULT_EXIT_COUNT) {
      go_to_level_state();
    } else if (state == STATE_STARTUP && bad_in_a_row >= FAULT_ENTER_COUNT) {
      go_to_fault();               /* sensor already broken at power-up */
    }
  } else {
    if (bad_in_a_row >= FAULT_ENTER_COUNT) {
      go_to_fault();               /* 3 bad readings -> FAULT */
    } else if (valid) {
      check_level();
    }
    /* 1 or 2 bad readings: keep everything as it is */
  }
}

int sm_get_state(void)
{
  return state;
}

/* What should the pump do now? */
int sm_get_pump(void)
{
  if (state == STATE_NORMAL || state == STATE_WARNING) {
    return operator_pump;          /* manual control */
  }
  if (state == STATE_CRITICAL) {
    if (critical_side == SIDE_HIGH) {
      return PUMP_DRAIN;           /* too full  -> pump water out */
    }
    if (critical_side == SIDE_LOW) {
      return PUMP_FILL;            /* too empty -> pump water in  */
    }
    return PUMP_STOP;
  }
  return PUMP_STOP;                /* STARTUP and FAULT: safe = off */
}

/* Buzzer: CRITICAL or FAULT, until the operator acknowledges (F7) */
bool sm_buzzer_wanted(void)
{
  if ((state == STATE_CRITICAL || state == STATE_FAULT) && alarm_acked == false) {
    return true;
  }
  return false;
}

void sm_get_status(tank_status_t *status)
{
  int percent;

  status->state = state;
  status->level_mm = level;

  percent = (level * 100) / LEVEL_FULL_MM;
  if (percent < 0) {
    percent = 0;
  }
  if (percent > 100) {
    percent = 100;
  }
  status->level_percent = percent;

  status->pump = sm_get_pump();

  if (state == STATE_NORMAL || state == STATE_WARNING) {
    status->control = CONTROL_MANUAL;
  } else if (state == STATE_CRITICAL) {
    status->control = CONTROL_AUTO;
  } else {
    status->control = CONTROL_SAFE;
  }

  if (state == STATE_CRITICAL || state == STATE_FAULT) {
    if (alarm_acked) {
      status->alarm = ALARM_ACKED;
    } else {
      status->alarm = ALARM_ACTIVE;
    }
  } else {
    status->alarm = ALARM_NONE;
  }

  status->crit_low_mm = crit_low;
  status->warn_low_mm = warn_low;
  status->warn_high_mm = warn_high;
  status->crit_high_mm = crit_high;
}

/* Operator: start or stop the pump. Only allowed in NORMAL and WARNING (F4, F8) */
int sm_command_pump(int direction)
{
  if (state != STATE_NORMAL && state != STATE_WARNING) {
    return RESULT_WRONG_STATE;
  }
  if (direction != PUMP_STOP && direction != PUMP_FILL && direction != PUMP_DRAIN) {
    return RESULT_UNKNOWN_COMMAND;
  }
  operator_pump = direction;
  return RESULT_OK;
}

/* Operator: acknowledge the alarm (stops the buzzer) */
int sm_command_ack(void)
{
  if (state != STATE_CRITICAL && state != STATE_FAULT) {
    return RESULT_NO_ALARM;
  }
  alarm_acked = true;
  return RESULT_OK;
}

/* Operator: new thresholds (F10). They must be in the right order and leave
 * room for the safe band. */
int sm_command_thresholds(int new_crit_low, int new_warn_low, int new_warn_high, int new_crit_high)
{
  if (!(new_crit_low < new_warn_low && new_warn_low < new_warn_high && new_warn_high < new_crit_high)) {
    return RESULT_BAD_THRESHOLDS;
  }
  if (new_warn_low + LEVEL_HYST_MM >= new_warn_high - LEVEL_HYST_MM) {
    return RESULT_BAD_THRESHOLDS;
  }
  crit_low = new_crit_low;
  warn_low = new_warn_low;
  warn_high = new_warn_high;
  crit_high = new_crit_high;
  return RESULT_OK;
}

const char *sm_state_name(int s)
{
  if (s == STATE_STARTUP)  return "STARTUP";
  if (s == STATE_NORMAL)   return "NORMAL";
  if (s == STATE_WARNING)  return "WARNING";
  if (s == STATE_CRITICAL) return "CRITICAL";
  if (s == STATE_FAULT)    return "FAULT";
  return "?";
}

const char *sm_pump_name(int pump)
{
  if (pump == PUMP_FILL)  return "filling";
  if (pump == PUMP_DRAIN) return "draining";
  return "stopped";
}

const char *sm_result_text(int result)
{
  if (result == RESULT_OK)              return "ok";
  if (result == RESULT_WRONG_STATE)     return "rejected: manual control only in NORMAL and WARNING";
  if (result == RESULT_NO_ALARM)        return "rejected: no alarm to acknowledge";
  if (result == RESULT_BAD_THRESHOLDS)  return "rejected: thresholds in wrong order";
  if (result == RESULT_UNKNOWN_COMMAND) return "rejected: unknown command";
  if (result == RESULT_BAD_HEIGHT)      return "rejected: sensor height out of range";
  return "?";
}
