/*
 * FlowState - state machine and command interface (hardware independent)
 */
#include "control.h"
#include "config.h"

typedef enum { SIDE_NONE = 0, SIDE_LOW, SIDE_HIGH } crit_side_t;

/* This one structure keeps every value belonging to the control system together.
 * It replaces many separate global variables and keeps this state private to
 * this file. Values are updated once per valid or invalid sensor reading. */
static struct {
  fsm_state_t state;
  crit_side_t side;             /* HIGH or LOW critical limit currently controlling valves */
  int16_t     level;            /* Latest filtered water level in millimetres */
  uint8_t     validStreak;
  uint8_t     invalidStreak;
  bool        initialising;     /* TRUE while the board is waiting for three good readings */
  bool        faultAnnounced;   /* TRUE after the sensor fault is confirmed */
  bool        acked;            /* TRUE after an active alarm is acknowledged */
  bool        manualIn;         /* Operator inflow valve request in NORMAL/WARNING */
  bool        manualOut;        /* Operator outflow valve request in NORMAL/WARNING */
  bool        outIn;            /* Inflow valve output sent to the hardware */
  bool        outOut;           /* Outflow valve output sent to the hardware */
  bool        alarmCond;        /* TRUE when a critical level or confirmed fault requires a buzzer */
  int16_t     warnLow;
  int16_t     warnHigh;
  int16_t     critLow;
  int16_t     critHigh;
} s;

/* ---------------------------------------------------------------- helpers */

/* Hysteresis means the water level must enter the middle band before a
 * WARNING or CRITICAL alarm is allowed to return to NORMAL. */
static bool in_band(int16_t lvl)
{
  return lvl >= (int16_t)(s.warnLow + LEVEL_HYST_MM) &&
         lvl <= (int16_t)(s.warnHigh - LEVEL_HYST_MM);
}

static fsm_state_t classify(int16_t lvl)
{
  /* Check critical limits first because they have the highest priority.
   * Low levels are checked at or below critLow.
   * High levels are checked at or above critHigh. */
  if (lvl >= s.critHigh || lvl <= s.critLow) {
    return ST_CRITICAL;
  }

  /* WARNING covers levels outside the normal window but not yet critical. */
  if (lvl < s.warnLow || lvl > s.warnHigh) {
    return ST_WARNING;
  }

  return ST_NORMAL;
}

static void enter_critical(void)
{
  s.state = ST_CRITICAL;
  s.acked = false;
  /* Automatic valve control replaces manual control while critical. */
  s.manualIn = false;
  s.manualOut = false;
  s.side = (s.level >= s.critHigh) ? SIDE_HIGH : SIDE_LOW;
}

static void enter_fault(bool announced)
{
  s.state = ST_FAULT;
  s.faultAnnounced = announced;
  s.acked = false;
  s.manualIn = false;
  s.manualOut = false;
  s.side = SIDE_NONE;
}

static void leave_fault(void)
{
  /* Exit the fault state after the required number of good readings.
   * Re-check the level immediately because the tank may already be critical. */
  s.initialising = false;
  s.faultAnnounced = false;
  s.acked = false;
  s.manualIn = false;
  s.manualOut = false;
  const fsm_state_t next = classify(s.level);        /* mode that matches the level */
  if (next == ST_CRITICAL) {
    enter_critical();
  } else {
    s.state = next;
  }
}

static void run_level_transitions(void)
{
  /* This switch contains the normal state changes caused by water level.
   * Sensor failures are handled separately by control_update(). */
  switch (s.state) {
    case ST_NORMAL: {
      fsm_state_t next = classify(s.level);
      if (next == ST_CRITICAL) {
        enter_critical();
      } else if (next == ST_WARNING) {
        s.state = ST_WARNING;
      }
      break;
    }
    case ST_WARNING:
      if (classify(s.level) == ST_CRITICAL) {
        enter_critical();
      } else if (in_band(s.level)) {
        s.state = ST_NORMAL;
      }
      break;

    case ST_CRITICAL:
      /* The upper-limit side opens the outflow valve.
       * The lower-limit side opens the inflow valve.
       * A level inside the hysteresis band closes both valves. */
      if (s.level >= s.critHigh) {
        s.side = SIDE_HIGH;
      } else if (s.level <= s.critLow) {
        s.side = SIDE_LOW;
      } else if (in_band(s.level)) {
        s.side = SIDE_NONE;
      }

      if (in_band(s.level) && s.acked) {
        s.state = ST_NORMAL;                         /* control returns to the operator */
        s.side = SIDE_NONE;
        s.manualIn = false;
        s.manualOut = false;
      }
      break;

    default:
      break;
  }
}

static void compute_outputs(void)
{
  /* Translate the state into the physical valve and alarm conditions.
   * This function does not touch pins; hal_outputs_apply() does that later. */
  bool in = false;
  bool out = false;

  switch (s.state) {
    case ST_NORMAL:
    case ST_WARNING:
      in = s.manualIn;
      out = s.manualOut;
      break;
    case ST_CRITICAL:
      if (s.side == SIDE_HIGH) {
        in = false;
        out = true;
      } else if (s.side == SIDE_LOW) {
        in = true;
        out = false;
      }
      break;
    case ST_FAULT:
      break;                                         /* F9: both closed */
  }
  s.outIn = in;
  s.outOut = out;
  s.alarmCond = (s.state == ST_CRITICAL) || (s.state == ST_FAULT && s.faultAnnounced);
}

/* ------------------------------------------------------------- public API */

void control_init(void)
{
  s.warnLow  = LEVEL_WARN_LOW_MM;
  s.warnHigh = LEVEL_WARN_HIGH_MM;
  s.critLow  = LEVEL_CRIT_LOW_MM;
  s.critHigh = LEVEL_CRIT_HIGH_MM;

  s.level = 0;
  s.validStreak = 0;
  s.invalidStreak = 0;
  s.manualIn = false;
  s.manualOut = false;
  s.initialising = true;
  enter_fault(false);                                /* power-up: closed valves, silent */
  compute_outputs();
}

void control_update(bool valid, int16_t level_mm)
{
  /* Count good and bad readings independently. The first good reading
   * resets the bad-reading count, and vice versa. */
  if (valid) {
    s.level = level_mm;
    if (s.validStreak < 255) {
      s.validStreak++;
    }
    s.invalidStreak = 0;
  } else {
    s.level = 0;
    if (s.invalidStreak < 255) {
      s.invalidStreak++;
    }
    s.validStreak = 0;
  }

  if (s.state != ST_FAULT) {
    /* Three bad readings turn a working system into a sensor fault.
     * Until then, one or two bad readings leave the existing state alone. */
    if (s.invalidStreak >= FAULT_ENTER_COUNT) {
      enter_fault(true);
    } else if (valid) {
      run_level_transitions();
    }
    /* 1 or 2 invalid readings: hold state and valves */
  } else {
    /* Faulted systems need three consecutive good readings before recovery.
     * The level is then classified again and the correct state is selected. */
    if (s.invalidStreak >= FAULT_ENTER_COUNT) {
      s.faultAnnounced = true;
    }
    if (s.validStreak >= FAULT_EXIT_COUNT) {
      leave_fault();
    }
  }
  compute_outputs();
}

void control_get_outputs(bool *valve_in_open, bool *valve_out_open, bool *alarm)
{
  *valve_in_open  = s.outIn;
  *valve_out_open = s.outOut;
  *alarm          = s.alarmCond && !s.acked;
}

fsm_state_t control_state(void) { return s.state; }

void control_get_status(control_status_t *st)
{
  st->state        = s.state;
  st->level_mm     = s.level;
  if (s.level <= 0) {
    st->level_pct = 0;
  } else if (s.level >= LEVEL_FULL_MM) {
    st->level_pct = 100;
  } else {
    st->level_pct = (uint8_t)(((int32_t)s.level * 100) / LEVEL_FULL_MM);
  }
  st->valve_in     = s.outIn;
  st->valve_out    = s.outOut;
  st->alarm        = s.alarmCond && !s.acked;
  st->alarm_acked  = s.alarmCond && s.acked;
  st->sensor_fault = (s.state == ST_FAULT) && s.faultAnnounced;
  st->initialising = s.initialising;
}

cmd_result_t control_cmd_valve(valve_id_t valve, bool open)
{
  if (s.state != ST_NORMAL && s.state != ST_WARNING) {
    return CMD_REJ_STATE;
  }

  bool in = s.manualIn;
  bool out = s.manualOut;
  if (valve == VALVE_IN) {
    in = open;
  } else {
    out = open;
  }
  if (in && out) {
    return CMD_REJ_INTERLOCK;
  }

  s.manualIn = in;
  s.manualOut = out;
  compute_outputs();
  return CMD_OK;      /* caller must push the outputs to the hardware */
}

cmd_result_t control_cmd_ack(void)
{
  if (!s.alarmCond) {
    return CMD_REJ_NO_ALARM;
  }
  s.acked = true;
  compute_outputs();
  return CMD_OK;
}

const char *control_result_text(cmd_result_t r)
{
  switch (r) {
    case CMD_OK:             return "ok";
    case CMD_REJ_STATE:      return "manual valve control is only allowed in NORMAL and WARNING";
    case CMD_REJ_INTERLOCK:  return "interlock: both valves cannot be open at the same time";
    case CMD_REJ_NO_ALARM:   return "no active alarm to acknowledge";
  }
  return "unknown";
}

bool control_set_thresholds(int16_t warn_low, int16_t warn_high,
                            int16_t crit_low, int16_t crit_high)
{
  if (!(crit_low < warn_low && warn_low < warn_high && warn_high < crit_high)) {
    return false;
  }
  if (!(warn_low + LEVEL_HYST_MM < warn_high - LEVEL_HYST_MM)) {
    return false;
  }
  s.warnLow = warn_low;
  s.warnHigh = warn_high;
  s.critLow = crit_low;
  s.critHigh = crit_high;
  return true;
}
