/*
 * FlowState - Wi-Fi communication with the gateway (see INTERFACE.md)
 *
 * The Arduino is a UDP client: it sends a small status packet to the gateway
 * every second and immediately on a change. The gateway's reply can carry one
 * operator command. Nothing here blocks: the safety loop keeps its 100 ms
 * rhythm even while the Wi-Fi is (re)connecting.
 */
#ifndef FLOWSTATE_COMMS_H
#define FLOWSTATE_COMMS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif

#endif /* FLOWSTATE_COMMS_H */
