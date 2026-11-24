/*
 * FlowState - Wi-Fi communication with the gateway (see INTERFACE.md)
 *
 * The Arduino is a UDP client: it sends a small status packet to the gateway
 * every second and immediately on a change. The gateway's reply can carry one
 * operator command. Nothing here blocks: the safety loop keeps its 100 ms
 * rhythm even while the Wi-Fi is (re)connecting.
 *
 * All logic is in comms.c (plain C). The only part that cannot be C is the
 * WiFiNINA library itself, which is C++. Its few calls are wrapped in the
 * net_* functions at the bottom of this file, implemented in main.ino
 * (the .ino is compiled as C++ anyway).
 */
#ifndef FLOWSTATE_COMMS_H
#define FLOWSTATE_COMMS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- used by main.ino ------------------------------------------------ */

/* Start the Wi-Fi module (non-blocking connect). Call once in setup(),
 * after hal_init() has put the outputs in their safe state. */
void comms_init(void);

/* Call once per 100 ms sample, after control_update().
 * Sends status when due, reads the gateway's reply and executes a command.
 * Returns true when an accepted command changed the outputs: the caller must
 * then push the outputs to the hardware (outputs_update()). */
bool comms_step(uint32_t tick);

/* True while associated with the access point (for debug output). */
bool comms_connected(void);

/* ---- Wi-Fi driver wrappers, implemented in main.ino (WiFiNINA) -------- */

bool net_wifi_present(void);                 /* false: no Wi-Fi module      */
void net_wifi_connect(const char *ssid, const char *pass);  /* returns at once */
bool net_wifi_connected(void);
void net_wifi_low_power(void);               /* modem sleep between beacons */
void net_udp_open(uint16_t local_port);
void net_udp_send(const uint8_t ip[4], uint16_t port, const char *data, size_t len);
int  net_udp_receive(char *buf, size_t max); /* bytes read, 0 = no packet   */

#ifdef __cplusplus
}
#endif

#endif /* FLOWSTATE_COMMS_H */
