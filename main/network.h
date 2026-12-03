/*
 * network.h - the Wi-Fi functions we need from the WiFiNINA library
 *
 * WiFiNINA is a C++ library, so it can not be used inside a .c file.
 * These small functions are written in main.ino (which is C++) and only
 * pass the work on to the library. thingspeak.c (plain C) calls them.
 */
#ifndef NETWORK_H
#define NETWORK_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool net_wifi_present(void);                 /* is the Wi-Fi chip there?      */
void net_wifi_start(const char *ssid, const char *password);  /* returns at once */
bool net_wifi_is_connected(void);
void net_wifi_low_power(void);               /* radio sleeps between beacons  */
void net_wifi_off(void);

bool net_find_ip(const char *host, uint8_t ip[4]);   /* DNS lookup            */

bool net_tcp_open(const uint8_t ip[4], int port);    /* connect to the server */
void net_tcp_send(const char *text, int length);
int  net_tcp_receive(char *buffer, int max_length);  /* bytes read, 0 = none  */
bool net_tcp_is_open(void);                          /* false = server closed */
void net_tcp_close(void);

#ifdef __cplusplus
}
#endif

#endif /* NETWORK_H */
