/*
 * FlowState - water tank level control with one pump (H-bridge) and a dashboard
 * Board: Arduino MKR WiFi 1010 (SAMD21G18A)
 *
 * HOW THE PROGRAM WORKS
 *
 *   Every 100 ms the timer TC3 gives an interrupt (timer.c). In that interrupt
 *   the complete control cycle runs (cycle.c):
 *       1. take the result of the ultrasonic measurement (sensor.c)
 *       2. filter it: median of 5 + average of 4 (filter.c)
 *       3. state machine: STARTUP / NORMAL / WARNING / CRITICAL / FAULT
 *          (statemachine.c)
 *       4. drive the pump through the H-bridge (pump.c)
 *       5. start the next measurement
 *
 *   The interrupt also wakes up the main loop below. The main loop then does
 *   the communication with the server on the laptop (comms.c):
 *       - every 1 s: HTTP POST of the status (level, pump, state, alarm, ...)
 *       - every 1 s: HTTP GET of the newest command (fill, drain, stop, ack)
 *   and after that the processor goes to sleep again (power.c) until the
 *   next interrupt.
 *
 *   The tank is controlled inside the interrupt, so it stays safe even when
 *   the Wi-Fi is slow or gone.
 *
 * FILES
 *   config.h        all pins, thresholds and times
 *   secrets.h       Wi-Fi password, server address and keys (make it from
 *                   secrets.example.h, it is not in git)
 *   gpio.c          pins via the PORT registers (no pinMode / digitalWrite)
 *   timer.c         100 ms interrupt (TC3) and microsecond stopwatch (TC4)
 *   sensor.c        HC-SR04, echo with an external interrupt (EIC)
 *   filter.c        edge filter
 *   statemachine.c  the states and the rules
 *   pump.c          H-bridge with 4 MOSFETs
 *   cycle.c         the 100 ms cycle
 *   power.c         sleep modes and switching off unused parts
 *   comms.c         HTTP POST / GET with the server on the laptop
 *   main.ino        setup(), loop(), the Wi-Fi library and the serial monitor
 *
 * Do not use attachInterrupt() anywhere: sensor.c has its own EIC_Handler.
 */
#include <WiFiNINA.h>
#include "utility/wifi_drv.h"

#include "config.h"
#include "gpio.h"
#include "timer.h"
#include "sensor.h"
#include "statemachine.h"
#include "pump.h"
#include "cycle.h"
#include "power.h"
#include "network.h"
#include "comms.h"

/* =========================================================================
 * WI-FI LIBRARY
 * WiFiNINA is C++, so these few functions are here and not in comms.c
 * ========================================================================= */
WiFiClient client;

bool net_wifi_present(void)
{
  return WiFi.status() != WL_NO_MODULE;
}

void net_wifi_start(const char *ssid, const char *password)
{
  /* WiFi.begin() waits up to 10 s until it is connected. We only want to
   * START connecting, so we call the same driver function that WiFi.begin()
   * uses inside. comms.c checks every second if we are connected. */
  WiFiDrv::wifiSetPassphrase(ssid, strlen(ssid), password, strlen(password));
}

bool net_wifi_is_connected(void)
{
  return WiFi.status() == WL_CONNECTED;
}

void net_wifi_low_power(void)
{
  WiFi.lowPowerMode();          /* radio sleeps between the beacons of the router */
}

void net_wifi_off(void)
{
  WiFi.end();
}

bool net_find_ip(const char *host, uint8_t ip[4])
{
  IPAddress address;

  /* "192.168.1.20" is already an address; a name needs a DNS lookup */
  if (address.fromString(host) == false && WiFi.hostByName(host, address) != 1) {
    return false;
  }
  ip[0] = address[0];
  ip[1] = address[1];
  ip[2] = address[2];
  ip[3] = address[3];
  return true;
}

bool net_tcp_open(const uint8_t ip[4], int port)
{
  IPAddress address(ip[0], ip[1], ip[2], ip[3]);
  return client.connect(address, port) == 1;
}

void net_tcp_send(const char *text, int length)
{
  client.write((const uint8_t *)text, length);
}

int net_tcp_receive(char *buffer, int max_length)
{
  int count = 0;

  while (client.available() > 0 && count < max_length) {
    buffer[count] = (char)client.read();
    count++;
  }
  return count;
}

bool net_tcp_is_open(void)
{
  return client.connected();
}

void net_tcp_close(void)
{
  client.stop();
}

/* =========================================================================
 * SERIAL MONITOR (only when DEBUG_SERIAL is 1)
 * Test commands, so you can test without water (idea from Junhao's version):
 *   SIM 12.5   pretend the level is 12.5 cm      FILL / DRAIN / STOP  pump
 *   SIM FAULT  pretend the sensor is broken      ACK                  alarm off
 *   REAL       use the real sensor again         HELP                 this list
 *   HEIGHT 25  sensor is 25 cm above the tank floor
 * ========================================================================= */
#if DEBUG_SERIAL
char serial_line[40];
int  serial_length = 0;

void print_result(const char *what, int result)
{
  Serial.print(what);
  Serial.print(" -> ");
  Serial.println(sm_result_text(result));
}

void handle_serial_command(String line)
{
  line.trim();
  line.toUpperCase();

  if (line == "HELP") {
    Serial.println("SIM <cm> | SIM FAULT | REAL | FILL | DRAIN | STOP | ACK | HEIGHT <cm>");
  } else if (line == "SIM FAULT") {
    cycle_simulate_fault();
    Serial.println("test: sensor fault");
  } else if (line.startsWith("SIM ")) {
    float cm = line.substring(4).toFloat();
    cycle_simulate_level((int)(cm * 10.0f));
    Serial.print("test: level ");
    Serial.print(cm, 1);
    Serial.println(" cm");
  } else if (line == "REAL") {
    cycle_use_real_sensor();
    Serial.println("real sensor");
  } else if (line == "FILL") {
    print_result("FILL", cycle_command_pump(PUMP_FILL));
  } else if (line == "DRAIN") {
    print_result("DRAIN", cycle_command_pump(PUMP_DRAIN));
  } else if (line == "STOP") {
    print_result("STOP", cycle_command_pump(PUMP_STOP));
  } else if (line == "ACK") {
    print_result("ACK", cycle_command_ack());
  } else if (line.startsWith("HEIGHT ")) {
    float cm = line.substring(7).toFloat();
    print_result("HEIGHT", cycle_command_sensor_height((int)(cm * 10.0f + 0.5f)));
  } else if (line.length() > 0) {
    Serial.println("unknown, type HELP");
  }
}

void read_serial(void)
{
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      serial_line[serial_length] = '\0';
      handle_serial_command(String(serial_line));
      serial_length = 0;
    } else if (serial_length < (int)sizeof(serial_line) - 1) {
      serial_line[serial_length] = c;
      serial_length++;
    }
  }
}

void print_status(void)
{
  tank_status_t st;
  cycle_get_status(&st);

  Serial.print(cycle_is_simulating() ? "[SIM] " : "[REAL] ");
  Serial.print("dist=");
  Serial.print(cycle_last_distance());
  Serial.print(cycle_last_valid() ? "mm " : "mm(INVALID) ");
  Serial.print("level=");
  Serial.print(st.level_mm / 10.0f, 1);
  Serial.print("cm ");
  Serial.print(st.level_percent);
  Serial.print("% | ");
  Serial.print(sm_state_name(st.state));
  Serial.print(" | pump ");
  Serial.print(sm_pump_name(st.pump));
  Serial.print(" | alarm ");
  Serial.print(st.alarm);
  Serial.print(" | wifi ");
  Serial.print(comms_wifi_connected() ? "ok" : "no");
  Serial.print(" up ");
  Serial.print(comms_uploads_ok());
  Serial.print("/");
  Serial.print(comms_uploads_failed());
  Serial.print(" cmd ");
  Serial.println(comms_last_command());
  Serial.print("    last answer: ");
  Serial.println(comms_debug_text());
}
#endif

/* =========================================================================
 * SETUP AND LOOP
 * ========================================================================= */
void setup()
{
  /* 1. outputs first, straight into the safe state: pump off */
  pump_init();

  /* 2. sensor (TRIG output, ECHO interrupt), state machine, filter */
  sensor_init();
  cycle_init();

  /* 3. serial monitor, or USB off to save energy */
#if DEBUG_SERIAL
  Serial.begin(115200);
#else
  USBDevice.detach();
#endif

  /* 4. energy settings and the timers */
  power_init();
  timer_init();

  /* 5. Wi-Fi: only starts connecting, does not wait */
  comms_init();

  /* 6. go: the 100 ms interrupt starts now */
  timer_start();
}

void loop()
{
  if (timer_new_tick()) {
    uint32_t tick = timer_ticks();

    /* the control cycle already ran in the interrupt; now communicate */
    comms_step(tick);

#if DEBUG_SERIAL
    read_serial();
    if (tick % 5 == 0) {
      print_status();          /* 2 times per second */
    }
#endif
  }

  /* sleep until the next interrupt */
  power_sleep();
}
