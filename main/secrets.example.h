/*
 * FlowState - Wi-Fi credentials and gateway address
 *
 * Copy this file to "secrets.h" in the same folder and fill in your values.
 * secrets.h is in .gitignore, so your password never ends up on GitHub.
 */
#ifndef FLOWSTATE_SECRETS_H
#define FLOWSTATE_SECRETS_H

#define WIFI_SSID     "your-network-name"
#define WIFI_PASS     "your-password"

/* IP address of the laptop that runs gateway/gateway.py.
 * Windows: run "ipconfig" and use the IPv4 address of the Wi-Fi adapter. */
#define GATEWAY_IP_A  192
#define GATEWAY_IP_B  168
#define GATEWAY_IP_C  1
#define GATEWAY_IP_D  100

#endif /* FLOWSTATE_SECRETS_H */
