/*
 * secrets.example.h - copy this file to "secrets.h" and fill in your values.
 *
 * secrets.h is in .gitignore, so passwords and API keys never go to GitHub.
 * The ThingSpeak keys are on the "API Keys" tab of each channel.
 */
#ifndef SECRETS_H
#define SECRETS_H

/* Wi-Fi network */
#define WIFI_SSID               "your-network-name"
#define WIFI_PASS               "your-password"

/* Channel 1 "FlowState status": the Arduino WRITES its status here */
#define STATUS_WRITE_KEY        "XXXXXXXXXXXXXXXX"

/* Channel 2 "FlowState commands": the Arduino READS the commands here */
#define COMMAND_CHANNEL_ID      "1234567"
#define COMMAND_READ_KEY        "XXXXXXXXXXXXXXXX"

#endif /* SECRETS_H */
