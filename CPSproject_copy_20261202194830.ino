/*
 * FlowState - Complete Integrated Firmware (Level Shifter REAL Mode + FSM + 3 LEDs)
 * Board: Arduino MKR WiFi 1010 (SAMD21G18A @ 48 MHz)
 */

#include <Arduino.h>

// ============================================================================
// 1. Pin & Polarity Definitions (Level Shifter LV output -> D1; 3x Active-HIGH LEDs -> GND)
// ============================================================================
constexpr uint8_t PIN_ECHO      = 1;  // D1 (1)  -> Level Shifter 3.3V side Echo output
constexpr uint8_t PIN_TRIG      = 3;  // D3 (~3) -> HC-SR04 Trig
constexpr uint8_t PIN_PUMP_IN   = 4;  // D4 (~4) -> Inflow Indicator / Pump (IN / Valve 1)
constexpr uint8_t PIN_PUMP_OUT  = 5;  // D5 (~5) -> Outflow Indicator / Pump (OUT / Valve 2)
constexpr uint8_t PIN_BUZZER    = 6;  // D6 (6)  -> Alarm Indicator / Buzzer (BUZ)
constexpr uint8_t PIN_DEBUG_ISR = 7;  // D7 (7)  -> Debug pin for 100 ms timer period measurement

constexpr bool PUMP_ACTIVE_LOW   = false;  // Active-HIGH: OFF = LOW, ON = HIGH
constexpr bool BUZZER_ACTIVE_LOW = false;  // Active-HIGH: OFF = LOW, ON = HIGH
constexpr bool BUZZER_ON_FAULT   = true;

// ============================================================================
// 2. Tank & Sensor Measurement Parameters
// ============================================================================
constexpr float TANK_HEIGHT_CM     = 20.0f;  // Full tank water height (0% = 0 cm, 100% = 20 cm)
constexpr float SENSOR_MOUNT_CM    = 22.0f;  // Vertical distance from sensor face to tank bottom (cm)
constexpr float CAL_SCALE          = 1.0f;
constexpr float CAL_OFFSET_CM      = 0.0f;

constexpr uint32_t ECHO_TIMEOUT_US = 10000;  // Echo timeout > 10 ms is treated as an invalid reading
constexpr float MIN_VALID_DIST_CM  = 1.5f;   // HC-SR04 minimum blind-zone distance
constexpr float MAX_VALID_DIST_CM  = 150.0f; // Maximum valid measurement range

// ============================================================================
// 3. State Machine & Threshold Definitions
// ============================================================================
enum SystemState : uint8_t {
  STATE_STARTUP  = 0,
  STATE_NORMAL   = 1,
  STATE_WARNING  = 2,
  STATE_CRITICAL = 3,
  STATE_FAULT    = 4
};

enum CriticalSide : uint8_t {
  CRIT_NONE = 0,
  CRIT_HIGH = 1,
  CRIT_LOW  = 2
};

constexpr float WARN_LOW_CM       = 5.0f;   // Enter WARNING below 5.0 cm
constexpr float WARN_HIGH_CM      = 15.0f;  // Enter WARNING above 15.0 cm
constexpr float CRIT_LOW_CM       = 2.0f;   // Enter CRITICAL at or below 2.0 cm (activates inflow)
constexpr float CRIT_HIGH_CM      = 18.0f;  // Enter CRITICAL at or above 18.0 cm (activates outflow)
constexpr float SAFE_BAND_LOW_CM  = 5.5f;   // Hysteresis safe band lower bound
constexpr float SAFE_BAND_HIGH_CM = 14.5f;  // Hysteresis safe band upper bound

constexpr uint8_t FAULT_SAMPLE_COUNT   = 3; // 3 consecutive invalid samples (0.3 s) trigger FAULT
constexpr uint8_t RECOVER_SAMPLE_COUNT = 3; // 3 consecutive valid samples (0.3 s) exit STARTUP / FAULT

// ============================================================================
// 4. Fast PORT Register Operations
// ============================================================================
inline void fastPinHigh(uint8_t pin) {
  PORT->Group[g_APinDescription[pin].ulPort].OUTSET.reg = (1ul << g_APinDescription[pin].ulPin);
}

inline void fastPinLow(uint8_t pin) {
  PORT->Group[g_APinDescription[pin].ulPort].OUTCLR.reg = (1ul << g_APinDescription[pin].ulPin);
}

inline void fastPinWrite(uint8_t pin, bool high) {
  if (high) fastPinHigh(pin);
  else fastPinLow(pin);
}

// ============================================================================
// 5. Shared ISR Variables & Mode Flags
// ============================================================================
volatile bool     g_measurementPending = false;
volatile bool     g_waitingForEcho     = false;
volatile bool     g_echoPulseReady     = false;
volatile uint32_t g_echoRiseUs         = 0;
volatile uint32_t g_echoPulseWidthUs   = 0;
volatile uint32_t g_triggerTimestampUs = 0;
volatile uint32_t g_sampleCounter      = 0;

// Default false: boot directly into REAL sensor mode; send 'SIM <cm>' via Serial to switch to simulation
bool  simModeEnabled  = false;
bool  simAutoPhysics  = true;
bool  simFaultActive  = false;
float simLevelCm      = 10.0f;

// ============================================================================
// 6. Filter & System State Variables
// ============================================================================
constexpr uint8_t MEDIAN_WIN = 5;
constexpr uint8_t MA_WIN     = 4;

float   medianBuf[MEDIAN_WIN] = {0};
uint8_t medianCount           = 0;
uint8_t medianIdx             = 0;

float   maBuf[MA_WIN]         = {0};
uint8_t maCount               = 0;
uint8_t maIdx                 = 0;

SystemState  currentState      = STATE_STARTUP;
CriticalSide critSide          = CRIT_NONE;
bool         wasInCriticalBand = false;

uint8_t consecutiveValid       = 0;
uint8_t consecutiveInvalid     = 0;

float lastDistCm               = 0.0f;
float rawLevelCm               = 0.0f;
float filteredLevelCm          = 0.0f;
float filteredLevelPct         = 0.0f;
bool  lastSampleValid          = false;

bool pumpInOn                  = false;
bool pumpOutOn                 = false;
bool buzzerActive              = false;
bool alarmAcknowledged         = false;

uint32_t startupBeepEndMs      = 0;
uint32_t lastPrintMs           = 0;

// Non-blocking Serial command buffer
constexpr uint8_t SERIAL_BUF_SIZE = 48;
char     serialBuf[SERIAL_BUF_SIZE];
uint8_t  serialBufLen          = 0;
uint32_t lastSerialRxMs        = 0;

// ============================================================================
// 7. D1 External Interrupt & TC3 100 ms Hardware Timer
// ============================================================================
void onEchoChange() {
  uint32_t nowUs = micros();
  if (digitalRead(PIN_ECHO) == HIGH) {
    g_echoRiseUs = nowUs;
  } else {
    if (g_waitingForEcho && g_echoRiseUs > 0) {
      g_echoPulseWidthUs = nowUs - g_echoRiseUs;
      g_echoPulseReady   = true;
      g_waitingForEcho   = false;
    }
  }
}

void TC3_Handler() {
  if (TC3->COUNT16.INTFLAG.bit.MC0) {
    TC3->COUNT16.INTFLAG.reg = TC_INTFLAG_MC0;
    fastPinHigh(PIN_DEBUG_ISR);

    g_echoRiseUs         = 0;
    g_echoPulseWidthUs   = 0;
    g_echoPulseReady     = false;
    g_waitingForEcho     = true;
    g_triggerTimestampUs = micros();
    g_measurementPending = true;
    g_sampleCounter++;

    fastPinLow(PIN_TRIG);
    delayMicroseconds(2);
    fastPinHigh(PIN_TRIG);
    delayMicroseconds(10);
    fastPinLow(PIN_TRIG);

    fastPinLow(PIN_DEBUG_ISR);
  }
}

void setupTimerTC3_100ms() {
  PM->APBCMASK.reg |= PM_APBCMASK_TC3;
  GCLK->CLKCTRL.reg = GCLK_CLKCTRL_CLKEN | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_ID_TCC2_TC3;
  while (GCLK->STATUS.bit.SYNCBUSY);

  TC3->COUNT16.CTRLA.reg = TC_CTRLA_SWRST;
  while (TC3->COUNT16.STATUS.bit.SYNCBUSY);
  while (TC3->COUNT16.CTRLA.bit.SWRST);

  // 48 MHz / 1024 = 46,875 Hz; 4688 ticks = 100.01 ms
  TC3->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 | TC_CTRLA_WAVEGEN_MFRQ | TC_CTRLA_PRESCALER_DIV1024;
  while (TC3->COUNT16.STATUS.bit.SYNCBUSY);

  TC3->COUNT16.CC[0].reg = 4687;
  while (TC3->COUNT16.STATUS.bit.SYNCBUSY);

  TC3->COUNT16.INTENSET.reg = TC_INTENSET_MC0;
  NVIC_DisableIRQ(TC3_IRQn);
  NVIC_ClearPendingIRQ(TC3_IRQn);
  NVIC_SetPriority(TC3_IRQn, 1);
  NVIC_EnableIRQ(TC3_IRQn);

  TC3->COUNT16.CTRLA.bit.ENABLE = 1;
  while (TC3->COUNT16.STATUS.bit.SYNCBUSY);
}

// ============================================================================
// 8. Edge Filter: Median 5 + Moving Average 4
// ============================================================================
void resetFilters() {
  medianCount = 0;
  medianIdx   = 0;
  maCount     = 0;
  maIdx       = 0;
}

float computeMedian5(float newVal) {
  medianBuf[medianIdx] = newVal;
  medianIdx = (medianIdx + 1) % MEDIAN_WIN;
  if (medianCount < MEDIAN_WIN) medianCount++;

  float temp[MEDIAN_WIN];
  for (uint8_t i = 0; i < medianCount; i++) temp[i] = medianBuf[i];
  for (uint8_t i = 1; i < medianCount; i++) {
    float key = temp[i];
    int8_t j = i - 1;
    while (j >= 0 && temp[j] > key) {
      temp[j + 1] = temp[j];
      j--;
    }
    temp[j + 1] = key;
  }
  return temp[medianCount / 2];
}

float applyEdgeFilter(float newLevelCm) {
  float med = computeMedian5(newLevelCm);
  maBuf[maIdx] = med;
  maIdx = (maIdx + 1) % MA_WIN;
  if (maCount < MA_WIN) maCount++;

  float sum = 0.0f;
  for (uint8_t i = 0; i < maCount; i++) sum += maBuf[i];
  return sum / maCount;
}

// ============================================================================
// 9. Output Driver, Dual-Pump Interlock & ACK Mute Interface
// ============================================================================
void applyHardwareOutputs() {
  if (pumpInOn && pumpOutOn) {
    pumpInOn  = false;
    pumpOutOn = false;
  }

  bool effectiveBuzzer = buzzerActive || (millis() < startupBeepEndMs);
  fastPinWrite(PIN_PUMP_IN,  PUMP_ACTIVE_LOW   ? !pumpInOn        : pumpInOn);
  fastPinWrite(PIN_PUMP_OUT, PUMP_ACTIVE_LOW   ? !pumpOutOn       : pumpOutOn);
  fastPinWrite(PIN_BUZZER,   BUZZER_ACTIVE_LOW ? !effectiveBuzzer : effectiveBuzzer);
}

bool commandPump(uint8_t pumpId, bool turnOn, String &rejectReason) {
  if (currentState != STATE_NORMAL && currentState != STATE_WARNING) {
    rejectReason = "Rejected: manual control allowed only in NORMAL or WARNING";
    return false;
  }
  bool nextIn  = (pumpId == 1) ? turnOn : pumpInOn;
  bool nextOut = (pumpId == 2) ? turnOn : pumpOutOn;

  if (nextIn && nextOut) {
    rejectReason = "Interlock blocked: IN and OUT cannot be ON simultaneously";
    return false;
  }
  pumpInOn  = nextIn;
  pumpOutOn = nextOut;
  applyHardwareOutputs();
  rejectReason = "OK";
  return true;
}

bool commandAcknowledge(String &rejectReason) {
  if (currentState != STATE_CRITICAL) {
    rejectReason = "Ignored: system is not in CRITICAL state";
    return false;
  }
  alarmAcknowledged = true;
  buzzerActive      = false;
  applyHardwareOutputs();
  rejectReason = "Alarm silenced; auto-recovery continues until level enters 5.5 - 14.5 cm";
  return true;
}

// ============================================================================
// 10. 5-State Decision FSM (FAULT > CRITICAL > WARNING > NORMAL; auto-recovers in safe band)
// ============================================================================
const char* stateToString(SystemState s) {
  switch (s) {
    case STATE_STARTUP:  return "STARTUP";
    case STATE_NORMAL:   return "NORMAL";
    case STATE_WARNING:  return "WARNING";
    case STATE_CRITICAL: return "CRITICAL";
    case STATE_FAULT:    return "FAULT";
    default:             return "UNKNOWN";
  }
}

SystemState classifyInitialState(float lvl) {
  if (lvl >= CRIT_HIGH_CM || lvl <= CRIT_LOW_CM) return STATE_CRITICAL;
  if (lvl > WARN_HIGH_CM  || lvl < WARN_LOW_CM)  return STATE_WARNING;
  return STATE_NORMAL;
}

void enterCriticalSide(CriticalSide side) {
  currentState      = STATE_CRITICAL;
  critSide          = side;
  wasInCriticalBand = true;
  alarmAcknowledged = false;
  buzzerActive      = true;
}

void evaluateStateMachine() {
  SystemState prevState = currentState;

  if (currentState == STATE_STARTUP) {
    pumpInOn = pumpOutOn = buzzerActive = false;
    if (consecutiveInvalid >= FAULT_SAMPLE_COUNT) {
      currentState = STATE_FAULT;
      resetFilters();
    } else if (consecutiveValid >= RECOVER_SAMPLE_COUNT) {
      SystemState initSt = classifyInitialState(filteredLevelCm);
      if (initSt == STATE_CRITICAL) {
        enterCriticalSide(filteredLevelCm >= CRIT_HIGH_CM ? CRIT_HIGH : CRIT_LOW);
      } else {
        currentState = initSt;
      }
    }
  } else if (consecutiveInvalid >= FAULT_SAMPLE_COUNT) {
    if (currentState != STATE_FAULT) {
      currentState = STATE_FAULT;
      resetFilters();
    }
    critSide     = CRIT_NONE;
    pumpInOn     = false;
    pumpOutOn    = false;
    buzzerActive = BUZZER_ON_FAULT;
  } else if (currentState == STATE_FAULT) {
    if (consecutiveValid >= RECOVER_SAMPLE_COUNT) {
      buzzerActive = false;
      SystemState recSt = classifyInitialState(filteredLevelCm);
      if (recSt == STATE_CRITICAL) {
        enterCriticalSide(filteredLevelCm >= CRIT_HIGH_CM ? CRIT_HIGH : CRIT_LOW);
      } else {
        currentState      = recSt;
        critSide          = CRIT_NONE;
        wasInCriticalBand = false;
      }
    } else {
      pumpInOn     = false;
      pumpOutOn    = false;
      buzzerActive = BUZZER_ON_FAULT;
    }
  } else {
    if (filteredLevelCm >= CRIT_HIGH_CM) {
      if (currentState != STATE_CRITICAL || critSide != CRIT_HIGH || !wasInCriticalBand) {
        enterCriticalSide(CRIT_HIGH);
      }
    } else if (filteredLevelCm <= CRIT_LOW_CM) {
      if (currentState != STATE_CRITICAL || critSide != CRIT_LOW || !wasInCriticalBand) {
        enterCriticalSide(CRIT_LOW);
      }
    } else {
      wasInCriticalBand = false;
    }

    if (currentState == STATE_CRITICAL) {
      if (filteredLevelCm >= SAFE_BAND_LOW_CM && filteredLevelCm <= SAFE_BAND_HIGH_CM) {
        pumpInOn          = false;
        pumpOutOn         = false;
        buzzerActive      = false;
        alarmAcknowledged = false;
        critSide          = CRIT_NONE;
        wasInCriticalBand = false;
        currentState      = STATE_NORMAL;
      } else {
        if (critSide == CRIT_HIGH && filteredLevelCm < SAFE_BAND_LOW_CM) {
          enterCriticalSide(CRIT_LOW);
        } else if (critSide == CRIT_LOW && filteredLevelCm > SAFE_BAND_HIGH_CM) {
          enterCriticalSide(CRIT_HIGH);
        }

        buzzerActive = !alarmAcknowledged;
        if (critSide == CRIT_HIGH) {
          pumpInOn  = false;
          pumpOutOn = true;
        } else if (critSide == CRIT_LOW) {
          pumpInOn  = true;
          pumpOutOn = false;
        }
      }
    } else {
      buzzerActive = false;
      if (currentState == STATE_NORMAL && (filteredLevelCm < WARN_LOW_CM || filteredLevelCm > WARN_HIGH_CM)) {
        currentState = STATE_WARNING;
      } else if (currentState == STATE_WARNING && (filteredLevelCm >= SAFE_BAND_LOW_CM && filteredLevelCm <= SAFE_BAND_HIGH_CM)) {
        currentState = STATE_NORMAL;
      }
    }
  }

  if (prevState != currentState) {
    Serial.print(">>> [TRANSITION @ ");
    Serial.print(millis());
    Serial.print(" ms] ");
    Serial.print(stateToString(prevState));
    Serial.print(" -> ");
    Serial.println(stateToString(currentState));
  }
}

// ============================================================================
// 11. Measurement Sample Finalization
// ============================================================================
void finalizeMeasurementSample(bool echoReceived, uint32_t pulseUs) {
  bool valid = false;
  float measuredLevel = 0.0f;
  lastDistCm = 0.0f;

  if (simModeEnabled) {
    if (!simFaultActive) {
      if (simAutoPhysics) {
        if (pumpInOn)  simLevelCm += 0.06f;
        if (pumpOutOn) simLevelCm -= 0.06f;
        simLevelCm = constrain(simLevelCm, 0.0f, TANK_HEIGHT_CM);
      }
      measuredLevel = simLevelCm;
      valid = true;
    }
  } else if (echoReceived && pulseUs > 0 && pulseUs <= ECHO_TIMEOUT_US) {
    float distCm = (pulseUs * 0.0343f) * 0.5f;
    lastDistCm = distCm;
    if (distCm >= MIN_VALID_DIST_CM && distCm <= MAX_VALID_DIST_CM) {
      measuredLevel = (SENSOR_MOUNT_CM - distCm) * CAL_SCALE + CAL_OFFSET_CM;
      if (measuredLevel >= -1.0f && measuredLevel <= TANK_HEIGHT_CM + 2.0f) {
        valid = true;
      }
    }
  }

  lastSampleValid = valid;
  if (valid) {
    rawLevelCm       = constrain(measuredLevel, 0.0f, TANK_HEIGHT_CM);
    filteredLevelCm  = applyEdgeFilter(rawLevelCm);
    filteredLevelPct = (filteredLevelCm / TANK_HEIGHT_CM) * 100.0f;

    if (consecutiveValid < 255) consecutiveValid++;
    consecutiveInvalid = 0;
  } else {
    if (consecutiveInvalid < 255) consecutiveInvalid++;
    consecutiveValid = 0;
  }

  evaluateStateMachine();
  applyHardwareOutputs();
}

// ============================================================================
// 12. Non-Blocking Serial Command Parser (supports 'No line ending')
// ============================================================================
bool parseStrictFloat(const char *str, float &outVal) {
  while (*str == ' ' || *str == '\t') str++;
  if (*str == '\0') return false;

  char *endPtr = nullptr;
  outVal = strtof(str, &endPtr);
  if (endPtr == str) return false;

  while (*endPtr == ' ' || *endPtr == '\t') endPtr++;
  return (*endPtr == '\0');
}

void executeSerialCommand(const char *rawCmd) {
  String cmd(rawCmd);
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.length() == 0) return;

  String msg;
  if (cmd == "REAL") {
    simModeEnabled = false;
    simFaultActive = false;
    resetFilters();
    Serial.println("[MODE] Switched to REAL HC-SR04 (Level Shifter -> D1)");
  } else if (cmd == "SIM FAULT") {
    simModeEnabled = true;
    simFaultActive = true;
    Serial.println("[SIM] Sensor FAULT injected");
  } else if (cmd == "SIM AUTO ON") {
    simAutoPhysics = true;
    Serial.println("[SIM] Closed-loop pump physics: ON");
  } else if (cmd == "SIM AUTO OFF") {
    simAutoPhysics = false;
    Serial.println("[SIM] Closed-loop pump physics: OFF");
  } else if (cmd.startsWith("SIM ")) {
    float val = 0.0f;
    if (parseStrictFloat(cmd.c_str() + 4, val)) {
      simModeEnabled = true;
      simFaultActive = false;
      simLevelCm     = constrain(val, 0.0f, TANK_HEIGHT_CM);
      Serial.print("[SIM] Level set to ");
      Serial.print(simLevelCm, 1);
      Serial.println(" cm");
    } else {
      Serial.println("[ERR] Invalid SIM argument");
    }
  } else if (cmd == "V1_ON")  { commandPump(1, true, msg);  Serial.println("[V1_ON] -> " + msg); }
    else if (cmd == "V1_OFF") { commandPump(1, false, msg); Serial.println("[V1_OFF] -> " + msg); }
    else if (cmd == "V2_ON")  { commandPump(2, true, msg);  Serial.println("[V2_ON] -> " + msg); }
    else if (cmd == "V2_OFF") { commandPump(2, false, msg); Serial.println("[V2_OFF] -> " + msg); }
    else if (cmd == "ACK")    { commandAcknowledge(msg);    Serial.println("[ACK] -> " + msg); }
    else {
      Serial.println("[ERR] Unknown command: " + cmd);
    }
}

void pollSerialNonBlocking() {
  uint32_t nowMs = millis();

  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    lastSerialRxMs = nowMs;

    if (c == '\n' || c == '\r') {
      if (serialBufLen > 0) {
        serialBuf[serialBufLen] = '\0';
        executeSerialCommand(serialBuf);
        serialBufLen = 0;
      }
    } else if (serialBufLen < SERIAL_BUF_SIZE - 1) {
      serialBuf[serialBufLen++] = c;
    }
  }

  if (serialBufLen > 0 && (nowMs - lastSerialRxMs >= 30)) {
    serialBuf[serialBufLen] = '\0';
    executeSerialCommand(serialBuf);
    serialBufLen = 0;
  }
}

// ============================================================================
// 13. Setup & Main Loop
// ============================================================================
void setup() {
  Serial.begin(115200);

  digitalWrite(PIN_PUMP_IN,   PUMP_ACTIVE_LOW   ? HIGH : LOW);
  digitalWrite(PIN_PUMP_OUT,  PUMP_ACTIVE_LOW   ? HIGH : LOW);
  digitalWrite(PIN_BUZZER,    BUZZER_ACTIVE_LOW ? HIGH : LOW);

  pinMode(PIN_TRIG,      OUTPUT);
  pinMode(PIN_ECHO,      INPUT);
  pinMode(PIN_PUMP_IN,   OUTPUT);
  pinMode(PIN_PUMP_OUT,  OUTPUT);
  pinMode(PIN_BUZZER,    OUTPUT);
  pinMode(PIN_DEBUG_ISR, OUTPUT);

  startupBeepEndMs = millis() + 200;
  applyHardwareOutputs();

  attachInterrupt(digitalPinToInterrupt(PIN_ECHO), onEchoChange, CHANGE);
  setupTimerTC3_100ms();

  Serial.println("=== FlowState Ready (Level Shifter REAL Mode + 3 Active-HIGH LEDs) ===");
}

void loop() {
  if (g_measurementPending) {
    if (simModeEnabled) {
      g_measurementPending = false;
      g_waitingForEcho     = false;
      finalizeMeasurementSample(true, 0);
    } else {
      bool readyCopy     = false;
      uint32_t pulseCopy = 0;
      uint32_t trigCopy  = 0;

      noInterrupts();
      readyCopy = g_echoPulseReady;
      pulseCopy = g_echoPulseWidthUs;
      trigCopy  = g_triggerTimestampUs;
      interrupts();

      if (readyCopy) {
        g_measurementPending = false;
        finalizeMeasurementSample(true, pulseCopy);
      } else if ((micros() - trigCopy) >= ECHO_TIMEOUT_US) {
        noInterrupts();
        g_waitingForEcho     = false;
        g_measurementPending = false;
        interrupts();
        finalizeMeasurementSample(false, 0);
      }
    }
  }

  pollSerialNonBlocking();

  uint32_t nowMs = millis();
  if (nowMs - lastPrintMs >= 500) {
    lastPrintMs = nowMs;
    Serial.print("["); Serial.print(simModeEnabled ? "SIM" : "REAL");
    Serial.print("] Dist="); Serial.print(lastDistCm, 1);
    Serial.print("cm | Level="); Serial.print(filteredLevelCm, 1);
    Serial.print("cm ("); Serial.print(filteredLevelPct, 0);
    Serial.print("%) | State="); Serial.print(stateToString(currentState));
    Serial.print(" | IN="); Serial.print(pumpInOn ? "ON" : "OFF");
    Serial.print(" | OUT="); Serial.print(pumpOutOn ? "ON" : "OFF");
    Serial.print(" | BUZ="); Serial.println(buzzerActive ? "ON" : "OFF");
  }
}