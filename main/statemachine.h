/*
 * statemachine.h - the brain of FlowState
 *
 * States (priority FAULT > CRITICAL > WARNING > NORMAL):
 *   STARTUP  : just powered on, pump off, wait for 3 good readings
 *   NORMAL   : level between the warning limits, operator controls the pump
 *   WARNING  : level < 5 cm or > 15 cm, operator still controls the pump
 *   CRITICAL : level <= 2 cm or >= 18 cm, the SYSTEM controls the pump,
 *              alarm until the operator acknowledges it
 *   FAULT    : 3 bad sensor readings, pump off, alarm
 *
 * The pump (H-bridge) has 3 possibilities: STOP, FILL or DRAIN.
 * One pump can never fill and drain at the same time, so the old valve
 * interlock (never both valves open) is automatically true.
 */
#ifndef STATEMACHINE_H
#define STATEMACHINE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* states (these numbers are also sent to ThingSpeak, field 5) */
#define STATE_STARTUP   0
#define STATE_NORMAL    1
#define STATE_WARNING   2
#define STATE_CRITICAL  3
#define STATE_FAULT     4

/* pump direction (ThingSpeak field 3) */
#define PUMP_STOP       0
#define PUMP_FILL       1     /* water into the tank glass  (was valve IN)  */
#define PUMP_DRAIN      2     /* water out of the tank glass (was valve OUT) */

/* who is in control (ThingSpeak field 4) */
#define CONTROL_MANUAL  0     /* the operator, from the dashboard            */
#define CONTROL_AUTO    1     /* the system itself (CRITICAL)                */
#define CONTROL_SAFE    2     /* nobody: pump off (STARTUP / FAULT)          */

/* alarm (ThingSpeak field 6) */
#define ALARM_NONE      0
#define ALARM_ACTIVE    1
#define ALARM_ACKED     2

/* result of a command (ThingSpeak field 8) */
#define RESULT_OK              0
#define RESULT_WRONG_STATE     1
#define RESULT_NO_ALARM        2
#define RESULT_BAD_THRESHOLDS  3
#define RESULT_UNKNOWN_COMMAND 4
#define RESULT_BAD_HEIGHT      5

/* everything the dashboard needs to know */
typedef struct {
  int state;
  int level_mm;
  int level_percent;
  int pump;              /* what the state machine wants: STOP/FILL/DRAIN */
  int control;
  int alarm;
  int crit_low_mm;
  int warn_low_mm;
  int warn_high_mm;
  int crit_high_mm;
} tank_status_t;

void sm_init(void);

/* Every 100 ms: one new reading. valid = false when the sensor failed. */
void sm_update(bool valid, int level_mm);

int  sm_get_state(void);
int  sm_get_pump(void);
bool sm_buzzer_wanted(void);
void sm_get_status(tank_status_t *status);

/* Commands from the operator. They return one of the RESULT_ values. */
int sm_command_pump(int direction);
int sm_command_ack(void);
int sm_command_thresholds(int crit_low_mm, int warn_low_mm, int warn_high_mm, int crit_high_mm);

/* Text for the dashboard / serial monitor */
const char *sm_state_name(int state);
const char *sm_pump_name(int pump);
const char *sm_result_text(int result);

#ifdef __cplusplus
}
#endif

#endif /* STATEMACHINE_H */
