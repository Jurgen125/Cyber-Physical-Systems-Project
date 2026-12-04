/*
 * secrets.example.h - copy this file to "secrets.h" and fill in your values.
 *
 * !!! STILL TO BE FILLED IN: the values below are only examples. The code
 * does not build without main/secrets.h, and it does not connect until
 * WIFI_SSID, WIFI_PASS and SERVER_HOST are your own values. !!!
 *
 * secrets.h is in .gitignore, so passwords and keys never go to GitHub.
 * The server on the laptop (server/flowstate_server.py) reads the keys from
 * this same file, so the Arduino and the server always match.
 * The keys are just passwords you make up (letters and digits).
 */
#ifndef SECRETS_H
#define SECRETS_H

/* Wi-Fi network */
#define WIFI_SSID               "your-network-name"
#define WIFI_PASS               "your-password"

/* The laptop that runs server/flowstate_server.py. The server prints its
 * address when it starts, for example "http://192.168.1.20:9100". */
#define SERVER_HOST             "192.168.1.20"
#define SERVER_PORT             9100

/* Channel 1 "FlowState status": the Arduino WRITES its status here */
#define STATUS_WRITE_KEY        "XXXXXXXXXXXXXXXX"

/* Channel 2 "FlowState commands": the Arduino READS the commands here */
#define COMMAND_CHANNEL_ID      "1234567"
#define COMMAND_READ_KEY        "XXXXXXXXXXXXXXXX"

#endif /* SECRETS_H */
