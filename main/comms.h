/*
 * comms.h - talk to the FlowState server (laptop) with HTTP POST and HTTP GET
 *
 *   POST /update                     -> send our status to the status channel
 *   GET  /channels/ID/feeds/last.json -> read the newest command from the
 *                                       command channel
 *
 * comms_step() is called by the main loop after every 100 ms interrupt.
 * It does at most ONE small piece of work per call, so the main loop goes
 * back to sleep quickly.
 */
#ifndef COMMS_H
#define COMMS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* commands in field 1 of the command channel */
#define CMD_FILL        1
#define CMD_DRAIN       2
#define CMD_STOP        3
#define CMD_ACK         4
#define CMD_THRESHOLDS  5
#define CMD_SENSOR_HEIGHT 6   /* field2 = sensor height in mm */

void comms_init(void);
void comms_step(uint32_t tick);

/* for the debug print */
bool comms_wifi_connected(void);
int  comms_uploads_ok(void);
int  comms_uploads_failed(void);
long comms_last_command(void);

/* Short text about the last HTTP answer, for the serial monitor */
const char *comms_debug_text(void);

#ifdef __cplusplus
}
#endif

#endif /* COMMS_H */
