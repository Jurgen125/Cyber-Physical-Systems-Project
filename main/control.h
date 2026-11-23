/*
 * FlowState - tank state machine and valve control
 *
 * NORMAL: operator controls the valves.
 * WARNING: operator controls the valves.
 * CRITICAL: the program controls the valves.
 * FAULT: both valves are closed.
 */
#ifndef FLOWSTATE_CONTROL_H
#define FLOWSTATE_CONTROL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { ST_NORMAL = 0, ST_WARNING, ST_CRITICAL, ST_FAULT } fsm_state_t;
typedef enum { VALVE_IN = 0, VALVE_OUT } valve_id_t;

/* A command can be accepted or rejected for a specific reason.
 * control_result_text() turns this value into a readable message. */
typedef enum {
  CMD_OK = 0,
  CMD_REJ_STATE,        /* manual valve control only in NORMAL / WARNING   */
  CMD_REJ_INTERLOCK,    /* would open both valves                          */
  CMD_REJ_NO_ALARM      /* nothing to acknowledge                          */
} cmd_result_t;

/* A readable copy of the current control state.
 * Other code can use this structure without directly changing the state
 * stored inside control.c. */
typedef struct {
  fsm_state_t state;
  int16_t     level_mm;
  uint8_t     level_pct;      /* 0..100                                    */
  bool        valve_in;       /* true = open                               */
  bool        valve_out;
  bool        alarm;          /* alarm active and NOT yet acknowledged     */
  bool        alarm_acked;
  bool        sensor_fault;   /* state == FAULT and fault confirmed        */
  bool        initialising;   /* power-up, waiting for 3 valid readings    */
} control_status_t;

void control_init(void);

/* Call once per 100 ms sample.
 * valid is false after a timeout or impossible sensor reading.
 * level_mm is the filtered water height and is ignored when valid is false. */
void control_update(bool valid, int16_t level_mm);

/* What the outputs should do now. alarm = buzzer request (before the beep
 * pattern is applied). */
void control_get_outputs(bool *valve_in_open, bool *valve_out_open, bool *alarm);

fsm_state_t control_state(void);

/* Copy the current level and output conditions into a display structure.
 * This does not change any valve or alarm output. */
void control_get_status(control_status_t *st);

/* ---- hooks for the web server / operator (not used yet) ---- */
cmd_result_t control_cmd_valve(valve_id_t valve, bool open);
cmd_result_t control_cmd_ack(void);
const char  *control_result_text(cmd_result_t r);   /* reason string for the dashboard */

/* F10 (Could): change thresholds at run time. Returns false and keeps the
 * old values if the ordering crit_low < warn_low < warn_high < crit_high
 * (with hysteresis room) is violated. */
bool control_set_thresholds(int16_t warn_low, int16_t warn_high,
                            int16_t crit_low, int16_t crit_high);

#ifdef __cplusplus
}
#endif

#endif /* FLOWSTATE_CONTROL_H */
