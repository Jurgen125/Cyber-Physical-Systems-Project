/*
 * thingspeak.h - talk to ThingSpeak with HTTP POST and HTTP GET
 *
 *   POST /update                     -> send our status to the status channel
 *   GET  /channels/ID/feeds/last.json -> read the newest command from the
 *                                       command channel
 *
 * thingspeak_step() is called by the main loop after every 100 ms interrupt.
 * It does at most ONE small piece of work per call, so the main loop goes
 * back to sleep quickly.
 */
#ifndef THINGSPEAK_H
#define THINGSPEAK_H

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

void thingspeak_init(void);
void thingspeak_step(uint32_t tick);

/* for the debug print */
bool thingspeak_wifi_connected(void);
int  thingspeak_uploads_ok(void);
int  thingspeak_uploads_failed(void);
long thingspeak_last_command(void);

#ifdef __cplusplus
}
#endif

#endif /* THINGSPEAK_H */
