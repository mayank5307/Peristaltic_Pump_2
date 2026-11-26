#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFiManager.h>
#include <math.h>
#include "index_html.h"  // <-- External HTML Web UI

// ---------------- Pin & LCD Definitions (ESP32-S3) ----------------
// Connect ACEBOTT 4-Button Module: V -> 3.3V, G -> GND, S -> BTN_ADC_PIN (ESP32-S3 ADC1: GPIO 1..10)
#define BTN_ADC_PIN 4

#define STM_RX    18  // Connects to STM32 PA2
#define STM_TX    17  // Connects to STM32 PA3

#define LCD_SDA   8
#define LCD_SCL   9
#define LCD_ADDR  0x27
#define LCD_COLS  16  // 16 columns per row
#define LCD_ROWS  2   // 2-line display (Cursor fixed on Row 0)
#define MAX_RPM   200 // Strict 200 RPM upper limit

LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS);
WebServer server(80);
Preferences prefs;

// ---------------- Data Structures ----------------
#define MAX_PRESETS 12
#define STORAGE_MAGIC 0x50554D35

struct LiquidPreset {
  bool     used;
  char     name[13];       // Max 12 chars for LCD
  float    defaultVolMl;   // Default dispense volume (mL)
  uint16_t defaultBottles; // Default number of bottles
  float    defaultPauseSec;// Pause between bottles (seconds)
  uint16_t rpm;            // Background auto-calculated RPM
  float    stepsPerMl;     // Calibration factor (Steps / mL)
};

struct SystemSettings {
  uint32_t magic;
  uint16_t primeRpm;
  bool     primeDirCW;     // "Prime In" direction (Prime Out automatically uses !primeDirCW)
  bool     doseDirCW;      // Filling Direction for Dosing Mode
  uint16_t accelRpmPerSec; // Smooth pickup rate (RPM/s)
  uint16_t decelRpmPerSec; // Smooth braking rate (RPM/s)
  float    mapVolLow;      // Point 1 Volume (e.g. 2.0 mL)
  uint16_t mapRpmLow;      // Point 1 Speed  (e.g. 50 RPM)
  float    mapVolHigh;     // Point 2 Volume (e.g. 10.0 mL)
  uint16_t mapRpmHigh;     // Point 2 Speed  (e.g. 200 RPM)
};

LiquidPreset presets[MAX_PRESETS];
SystemSettings sysCfg;

// ---------------- Runtime State Machine ----------------
enum RunState : uint8_t {
  STATE_IDLE = 0,
  STATE_PRIMING_IN,
  STATE_PRIMING_OUT,
  STATE_DOSING_PUMPING,
  STATE_DOSING_PAUSED,
  STATE_DOSING_COMPLETE
};

enum LcdScreen : uint8_t {
  SCR_MAIN_MENU = 0,
  SCR_PRIME_MENU,
  SCR_DOSE_SETUP,
  SCR_DOSE_ACTIVE
};

RunState runState = STATE_IDLE;
LcdScreen currentScreen = SCR_MAIN_MENU;
volatile bool otaInProgress = false;

// Active Dosing Job Parameters
uint8_t  selectedPresetIdx   = 0;
float    jobVolumeMl         = 10.0f;
uint16_t jobTotalBottles     = 10;
float    jobPauseSec         = 2.0f;

// Live Batch & Cumulative Bottle Counter
uint16_t currentBottle       = 0;
uint32_t totalFilledBottles  = 0;
int32_t  targetBottleSteps   = 0;
int32_t  liveSteps           = 0;
uint32_t pauseStartMs        = 0;

// LCD Cursor State (Always anchored on Row 0)
int8_t   menuCursor          = 0;
bool     isEditingValue      = false;
bool     lcdDirty            = true;
uint32_t lastLcdRefreshMs    = 0;

// 4-Button Analog Keypad State
enum ButtonId : uint8_t {
  BTN_NONE = 0,
  BTN_LEFT,   // Back
  BTN_RIGHT,  // Enter ("light" button)
  BTN_UP,     // Increment
  BTN_DOWN    // Decrement
};

ButtonId stableBtn      = BTN_NONE;
ButtonId lastRawBtn     = BTN_NONE;
uint32_t lastDebounceMs = 0;
uint32_t btnPressedAtMs = 0;
uint32_t btnRepeatAtMs  = 0;

const uint32_t DEBOUNCE_MS     = 30;
const uint32_t REPEAT_DELAY_MS = 450; // Hold Up/Down to auto-adjust values
const uint32_t REPEAT_RATE_MS  = 110;

// UART Receive Buffer
char    stmRxBuf[48];
uint8_t stmRxIdx = 0;

// Forward declarations
void stopAllPump(bool backToSetup);
void printLcdRow(uint8_t row, const char *text);
const char *buttonName(ButtonId btn);

// ---------------- Helper & Linear Speed Calculation Functions ----------------
uint16_t clampRpmValue(int rpmVal) {
  if (rpmVal < 10) return 10;
  if (rpmVal > MAX_RPM) return MAX_RPM;
  return (uint16_t)rpmVal;
}

uint16_t clampRateValue(int rateVal) {
  if (rateVal < 10) return 10;
  if (rateVal > 1000) return 1000;
  return (uint16_t)rateVal;
}

// Calculates motor speed linearly from volume (mL) in the background
uint16_t calcRpmForVolume(float volMl) {
  float v1 = sysCfg.mapVolLow;
  float v2 = sysCfg.mapVolHigh;
  float r1 = (float)sysCfg.mapRpmLow;
  float r2 = (float)sysCfg.mapRpmHigh;

  if (fabsf(v2 - v1) < 0.01f) {
    return clampRpmValue((int)roundf(r2));
  }
  float rpm = r1 + ((volMl - v1) / (v2 - v1)) * (r2 - r1);
  return clampRpmValue((int)roundf(rpm));
}

// Helper: Web app is UNLOCKED at all times EXCEPT when machine is in Dosing Mode or OTA
bool isWebEditAllowed() {
  if (otaInProgress) return false;
  return (currentScreen != SCR_DOSE_SETUP && currentScreen != SCR_DOSE_ACTIVE);
}

bool isPrimingActive() {
  return (runState == STATE_PRIMING_IN || runState == STATE_PRIMING_OUT);
}

// ---------------- Cursor Clamp & Screen Change ----------------
void clampCursor(int8_t totalItems) {
  if (menuCursor < 0) menuCursor = 0;
  if (menuCursor >= totalItems) menuCursor = totalItems - 1;
}

void changeScreen(LcdScreen newScreen, int8_t initialCursor = 0) {
  currentScreen = newScreen;
  menuCursor = initialCursor;
  isEditingValue = false;
  lcdDirty = true;
}

// ---------------- Storage (NVS Preferences) ----------------
void saveAllToFlash() {
  prefs.begin("pump_app", false);
  prefs.putBytes("sys", &sysCfg, sizeof(SystemSettings));
  prefs.putBytes("presets", presets, sizeof(presets));
  prefs.end();
}

void loadPresetIntoJob(uint8_t idx);

void initDefaultStorage() {
  prefs.begin("pump_app", false);
  size_t sysLen = prefs.getBytesLength("sys");
  size_t preLen = prefs.getBytesLength("presets");

  if (sysLen == sizeof(SystemSettings) && preLen == sizeof(presets)) {
    prefs.getBytes("sys", &sysCfg, sizeof(SystemSettings));
    prefs.getBytes("presets", presets, sizeof(presets));
    prefs.end();
    if (sysCfg.magic == STORAGE_MAGIC) {
      sysCfg.primeRpm       = clampRpmValue(sysCfg.primeRpm);
      sysCfg.accelRpmPerSec = clampRateValue(sysCfg.accelRpmPerSec);
      sysCfg.decelRpmPerSec = clampRateValue(sysCfg.decelRpmPerSec);
      sysCfg.mapRpmLow      = clampRpmValue(sysCfg.mapRpmLow);
      sysCfg.mapRpmHigh     = clampRpmValue(sysCfg.mapRpmHigh);
      for (int i = 0; i < MAX_PRESETS; i++) {
        presets[i].rpm = calcRpmForVolume(presets[i].defaultVolMl);
      }
      loadPresetIntoJob(0);
      return;
    }
  }
  prefs.end();

  // First boot defaults
  sysCfg.magic          = STORAGE_MAGIC;
  sysCfg.primeRpm       = 180;
  sysCfg.primeDirCW     = true;
  sysCfg.doseDirCW      = true;
  sysCfg.accelRpmPerSec = 150;
  sysCfg.decelRpmPerSec = 150;
  sysCfg.mapVolLow      = 2.0f;
  sysCfg.mapRpmLow      = 50;
  sysCfg.mapVolHigh     = 10.0f;
  sysCfg.mapRpmHigh     = 200;

  memset(presets, 0, sizeof(presets));

  presets[0] = LiquidPreset{true, "Water 10mL", 10.0f, 10, 2.0f, 200, 1951.0f};
  presets[1] = LiquidPreset{true, "Water 2mL",   2.0f, 10, 2.0f,  50, 1951.0f};
  presets[2] = LiquidPreset{true, "Water 20mL", 20.0f,  5, 3.0f, 200, 1951.0f};

  saveAllToFlash();
  loadPresetIntoJob(0);
}

int countActivePresets() {
  int c = 0;
  for (int i = 0; i < MAX_PRESETS; i++) {
    if (presets[i].used) c++;
  }
  return c;
}

int getNextUsedPreset(int current, int dir) {
  for (int step = 1; step <= MAX_PRESETS; step++) {
    int idx = (current + dir * step + MAX_PRESETS * 4) % MAX_PRESETS;
    if (presets[idx].used) return idx;
  }
  return current;
}

void loadPresetIntoJob(uint8_t idx) {
  if (idx >= MAX_PRESETS || !presets[idx].used) {
    idx = getNextUsedPreset(0, 1);
  }
  selectedPresetIdx = idx;
  jobVolumeMl       = presets[idx].defaultVolMl;
  jobTotalBottles   = presets[idx].defaultBottles;
  jobPauseSec       = presets[idx].defaultPauseSec;
}

// ---------------- Pump & STM32 Control Functions (Physical LCD Only) ----------------
void sendStmCmd(const char *cmd) {
  Serial2.println(cmd);
  Serial.print("[STM32 TX] ");
  Serial.println(cmd);
}

void syncRampToStm() {
  char buf[32];
  snprintf(buf, sizeof(buf), "A,%u,%u", sysCfg.accelRpmPerSec, sysCfg.decelRpmPerSec);
  sendStmCmd(buf);
}

// primeIn = true  -> Fill liquid into tube (uses sysCfg.primeDirCW)
// primeIn = false -> Empty liquid from tube (uses !sysCfg.primeDirCW)
void startPriming(bool primeIn) {
  if (otaInProgress) return;

  if (isPrimingActive()) {
    sendStmCmd("S,0");
  }

  char buf[32];
  sysCfg.primeRpm = clampRpmValue(sysCfg.primeRpm);
  bool dirCW = primeIn ? sysCfg.primeDirCW : !sysCfg.primeDirCW;

  syncRampToStm();
  snprintf(buf, sizeof(buf), "D,%d", dirCW ? 1 : 0);
  sendStmCmd(buf);
  snprintf(buf, sizeof(buf), "V,%u", sysCfg.primeRpm);
  sendStmCmd(buf);
  sendStmCmd("Z");
  sendStmCmd("S,1");

  liveSteps = 0;
  runState = primeIn ? STATE_PRIMING_IN : STATE_PRIMING_OUT;
  if (currentScreen != SCR_PRIME_MENU) {
    changeScreen(SCR_PRIME_MENU, primeIn ? 0 : 1);
  }
  lcdDirty = true;
}

void stopAllPump(bool backToSetup = false) {
  if (isPrimingActive()) {
    sendStmCmd("S,0");
  } else {
    sendStmCmd("X");
  }
  runState = STATE_IDLE;
  if (backToSetup && currentScreen == SCR_DOSE_ACTIVE) {
    changeScreen(SCR_DOSE_SETUP, 4);
  }
  lcdDirty = true;
}

void startSingleBottleDose() {
  if (otaInProgress) return;

  LiquidPreset &p = presets[selectedPresetIdx];
  uint16_t autoRpm = calcRpmForVolume(jobVolumeMl);
  p.rpm = calcRpmForVolume(p.defaultVolMl);

  targetBottleSteps = (int32_t)roundf(jobVolumeMl * p.stepsPerMl);
  if (targetBottleSteps < 10) targetBottleSteps = 10;

  liveSteps = 0;
  runState = STATE_DOSING_PUMPING;

  char cmd[64];
  snprintf(cmd, sizeof(cmd), "M,%ld,%u,%d,%u,%u",
           (long)targetBottleSteps,
           autoRpm,
           sysCfg.doseDirCW ? 1 : 0,
           sysCfg.accelRpmPerSec,
           sysCfg.decelRpmPerSec);
  sendStmCmd(cmd);
  lcdDirty = true;
}

void startBatchDosing() {
  if (otaInProgress) return;
  if (jobTotalBottles < 1) jobTotalBottles = 1;
  currentBottle = 1;
  changeScreen(SCR_DOSE_ACTIVE, 0);
  startSingleBottleDose();
}

// ---------------- 2-Line LCD Rendering (Cursor Fixed on Row 0, No RPM Shown) ----------------
void printLcdRow(uint8_t row, const char *text) {
  if (row >= LCD_ROWS) return;
  char padded[LCD_COLS + 1];
  snprintf(padded, sizeof(padded), "%-*.*s", LCD_COLS, LCD_COLS, text);
  lcd.setCursor(0, row);
  lcd.print(padded);
}

void formatMainMenuItem(int8_t item, char pfx, char *out, size_t len) {
  switch (item) {
    case 0:
      snprintf(out, len, "%c1.Priming Mode", pfx);
      break;
    case 1:
      snprintf(out, len, "%c2.Dosing Mode", pfx);
      break;
    case 2:
      if (WiFi.status() == WL_CONNECTED) {
        snprintf(out, len, "%c%s", pfx, WiFi.localIP().toString().c_str());
      } else {
        snprintf(out, len, "%cAP:Peristaltic", pfx);
      }
      break;
    default:
      snprintf(out, len, "");
      break;
  }
}

void formatPrimeMenuItem(int8_t item, char pfx, char *out, size_t len) {
  switch (item) {
    case 0:
      snprintf(out, len, "%cPrime In :[%s]", pfx, (runState == STATE_PRIMING_IN) ? "RUN " : "STOP");
      break;
    case 1:
      snprintf(out, len, "%cPrime Out:[%s]", pfx, (runState == STATE_PRIMING_OUT) ? "RUN " : "STOP");
      break;
    case 2:
      snprintf(out, len, "%c[<< Back      ]", pfx);
      break;
    default:
      snprintf(out, len, "");
      break;
  }
}

void formatDoseSetupItem(int8_t item, char pfx, char *out, size_t len) {
  switch (item) {
    case 0:
      snprintf(out, len, "%cLiq:%-11s", pfx, presets[selectedPresetIdx].name);
      break;
    case 1:
      snprintf(out, len, "%cVol: %5.1f mL", pfx, jobVolumeMl);
      break;
    case 2:
      snprintf(out, len, "%cBottles: %-4u", pfx, jobTotalBottles);
      break;
    case 3:
      snprintf(out, len, "%cPause: %4.1f s", pfx, jobPauseSec);
      break;
    case 4:
      snprintf(out, len, "%c[START CYCLE ]", pfx);
      break;
    case 5:
      snprintf(out, len, "%cCnt:%-4lu[Reset]", pfx, (unsigned long)totalFilledBottles);
      break;
    case 6:
      snprintf(out, len, "%c[<< Back     ]", pfx);
      break;
    default:
      snprintf(out, len, "");
      break;
  }
}

void formatDoseEndItem(int8_t item, char pfx, char *out, size_t len) {
  switch (item) {
    case 0:
      snprintf(out, len, "%cDone! Tot:%-4lu", pfx, (unsigned long)totalFilledBottles);
      break;
    case 1:
      snprintf(out, len, "%c[Reset Counter]", pfx);
      break;
    default:
      snprintf(out, len, "");
      break;
  }
}

void renderLcd() {
  if (otaInProgress) return;

  char line0[24];
  char line1[24];

  if (currentScreen == SCR_MAIN_MENU) {
    clampCursor(3);
    formatMainMenuItem(menuCursor, '>', line0, sizeof(line0));
    formatMainMenuItem(menuCursor + 1, ' ', line1, sizeof(line1));
    printLcdRow(0, line0);
    printLcdRow(1, line1);
  }
  else if (currentScreen == SCR_PRIME_MENU) {
    clampCursor(3);
    formatPrimeMenuItem(menuCursor, '>', line0, sizeof(line0));
    formatPrimeMenuItem(menuCursor + 1, ' ', line1, sizeof(line1));
    printLcdRow(0, line0);
    printLcdRow(1, line1);
  }
  else if (currentScreen == SCR_DOSE_SETUP) {
    clampCursor(7);
    char activePfx = isEditingValue ? '*' : '>';
    formatDoseSetupItem(menuCursor, activePfx, line0, sizeof(line0));
    formatDoseSetupItem(menuCursor + 1, ' ', line1, sizeof(line1));
    printLcdRow(0, line0);
    printLcdRow(1, line1);
  }
  else if (currentScreen == SCR_DOSE_ACTIVE) {
    if (runState == STATE_DOSING_PUMPING) {
      snprintf(line0, sizeof(line0), ">Btl:%u/%u Tot:%lu",
               currentBottle, jobTotalBottles, (unsigned long)totalFilledBottles);
      printLcdRow(0, line0);

      int pct = (targetBottleSteps > 0) ? (int)((liveSteps * 100L) / targetBottleSteps) : 0;
      if (pct > 100) pct = 100;
      if (pct < 0) pct = 0;
      int bars = (pct * 8) / 100;
      char barStr[9];
      for (int i = 0; i < 8; i++) barStr[i] = (i < bars) ? '#' : '-';
      barStr[8] = '\0';

      snprintf(line1, sizeof(line1), " [%s] %3d%%", barStr, pct);
      printLcdRow(1, line1);
    }
    else if (runState == STATE_DOSING_PAUSED) {
      uint32_t elapsed = millis() - pauseStartMs;
      uint32_t totalPauseMs = (uint32_t)(jobPauseSec * 1000.0f);
      float remSec = (elapsed < totalPauseMs) ? ((totalPauseMs - elapsed) / 1000.0f) : 0.0f;

      snprintf(line0, sizeof(line0), ">Btl:%u/%u Tot:%lu",
               currentBottle, jobTotalBottles, (unsigned long)totalFilledBottles);
      printLcdRow(0, line0);
      snprintf(line1, sizeof(line1), " Next in : %4.1fs", remSec);
      printLcdRow(1, line1);
    }
    else if (runState == STATE_DOSING_COMPLETE) {
      clampCursor(2);
      formatDoseEndItem(menuCursor, '>', line0, sizeof(line0));
      formatDoseEndItem(menuCursor + 1, ' ', line1, sizeof(line1));
      printLcdRow(0, line0);
      printLcdRow(1, line1);
    }
    else {
      printLcdRow(0, ">[<-: Return    ]");
      snprintf(line1, sizeof(line1), " Stopped Tot:%lu", (unsigned long)totalFilledBottles);
      printLcdRow(1, line1);
    }
  }
}

// ---------------- 4-Button Analog Decoding & Navigation ----------------
ButtonId decodeAnalogButton(int adc) {
  if (adc > 3750) return BTN_NONE;   // Idle (~4095 when unpressed)
  if (adc < 400)  return BTN_DOWN;   // ~60   -> Down (Decrement)
  if (adc < 1600) return BTN_LEFT;   // ~800  -> Left (Back)
  if (adc < 2900) return BTN_UP;     // ~2400 -> Up (Increment)
  return BTN_RIGHT;                  // ~3400 -> Right / Light (Enter)
}

int readAveragedAdc() {
  uint32_t sum = 0;
  for (int i = 0; i < 4; i++) {
    sum += analogRead(BTN_ADC_PIN);
  }
  return (int)(sum / 4);
}

void adjustParameter(int8_t delta) {
  if (currentScreen == SCR_DOSE_SETUP && isEditingValue) {
    if (menuCursor == 0) {
      int nextIdx = getNextUsedPreset(selectedPresetIdx, (delta > 0) ? 1 : -1);
      loadPresetIntoJob((uint8_t)nextIdx);
    } else if (menuCursor == 1) {
      jobVolumeMl += delta * 0.1f;
      if (jobVolumeMl < 0.1f) jobVolumeMl = 0.1f;
      if (jobVolumeMl > 500.0f) jobVolumeMl = 500.0f;
      jobVolumeMl = roundf(jobVolumeMl * 10.0f) / 10.0f;
    } else if (menuCursor == 2) {
      int32_t b = (int32_t)jobTotalBottles + delta;
      if (b < 1) b = 1;
      if (b > 500) b = 500;
      jobTotalBottles = (uint16_t)b;
    } else if (menuCursor == 3) {
      jobPauseSec += delta * 0.1f;
      if (jobPauseSec < 0.1f) jobPauseSec = 0.1f;
      if (jobPauseSec > 120.0f) jobPauseSec = 120.0f;
      jobPauseSec = roundf(jobPauseSec * 10.0f) / 10.0f;
    }
    lcdDirty = true;
  }
}

void handleUpButton() {
  if (currentScreen == SCR_DOSE_SETUP && isEditingValue) {
    adjustParameter(+1);
    return;
  }
  if (currentScreen == SCR_MAIN_MENU) {
    menuCursor--;
    clampCursor(3);
  } else if (currentScreen == SCR_PRIME_MENU) {
    menuCursor--;
    clampCursor(3);
  } else if (currentScreen == SCR_DOSE_SETUP) {
    menuCursor--;
    clampCursor(7);
  } else if (currentScreen == SCR_DOSE_ACTIVE && runState == STATE_DOSING_COMPLETE) {
    menuCursor--;
    clampCursor(2);
  }
  lcdDirty = true;
}

void handleDownButton() {
  if (currentScreen == SCR_DOSE_SETUP && isEditingValue) {
    adjustParameter(-1);
    return;
  }
  if (currentScreen == SCR_MAIN_MENU) {
    menuCursor++;
    clampCursor(3);
  } else if (currentScreen == SCR_PRIME_MENU) {
    menuCursor++;
    clampCursor(3);
  } else if (currentScreen == SCR_DOSE_SETUP) {
    menuCursor++;
    clampCursor(7);
  } else if (currentScreen == SCR_DOSE_ACTIVE && runState == STATE_DOSING_COMPLETE) {
    menuCursor++;
    clampCursor(2);
  }
  lcdDirty = true;
}

void handleRightEnterButton() {
  if (currentScreen == SCR_MAIN_MENU) {
    if (menuCursor == 0) {
      changeScreen(SCR_PRIME_MENU, 0);
    } else if (menuCursor == 1) {
      changeScreen(SCR_DOSE_SETUP, 0);
    }
  }
  else if (currentScreen == SCR_PRIME_MENU) {
    if (menuCursor == 0) {
      if (runState == STATE_PRIMING_IN) stopAllPump(false);
      else startPriming(true);
    } else if (menuCursor == 1) {
      if (runState == STATE_PRIMING_OUT) stopAllPump(false);
      else startPriming(false);
    } else if (menuCursor == 2) {
      stopAllPump(false);
      changeScreen(SCR_MAIN_MENU, 0);
    }
  }
  else if (currentScreen == SCR_DOSE_SETUP) {
    if (menuCursor <= 3) {
      isEditingValue = !isEditingValue;
    } else if (menuCursor == 4) {
      startBatchDosing();
    } else if (menuCursor == 5) {
      totalFilledBottles = 0;
    } else if (menuCursor == 6) {
      changeScreen(SCR_MAIN_MENU, 1);
    }
  }
  else if (currentScreen == SCR_DOSE_ACTIVE) {
    if (runState == STATE_DOSING_COMPLETE) {
      if (menuCursor == 1) {
        totalFilledBottles = 0;
      }
      runState = STATE_IDLE;
      changeScreen(SCR_DOSE_SETUP, 4);
    }
  }
  lcdDirty = true;
}

void handleLeftBackButton() {
  if (currentScreen == SCR_DOSE_SETUP && isEditingValue) {
    isEditingValue = false;
    lcdDirty = true;
    return;
  }

  if (currentScreen == SCR_PRIME_MENU) {
    stopAllPump(false);
    changeScreen(SCR_MAIN_MENU, 0);
  }
  else if (currentScreen == SCR_DOSE_SETUP) {
    changeScreen(SCR_MAIN_MENU, 1);
  }
  else if (currentScreen == SCR_DOSE_ACTIVE) {
    if (runState == STATE_DOSING_PUMPING || runState == STATE_DOSING_PAUSED) {
      stopAllPump(true);
    } else {
      runState = STATE_IDLE;
      changeScreen(SCR_DOSE_SETUP, 4);
    }
  }
  lcdDirty = true;
}

void dispatchButton(ButtonId btn) {
  switch (btn) {
    case BTN_LEFT:  handleLeftBackButton();   break;
    case BTN_RIGHT: handleRightEnterButton(); break;
    case BTN_UP:    handleUpButton();         break;
    case BTN_DOWN:  handleDownButton();       break;
    default: break;
  }
}

void pollAnalogButtons(uint32_t now) {
  int adc = readAveragedAdc();
  ButtonId rawBtn = decodeAnalogButton(adc);

  // Print raw ADC value every 250 ms for calibration on ESP32-S3
  static uint32_t lastAdcLogMs = 0;
  if (now - lastAdcLogMs >= 250) {
    lastAdcLogMs = now;
    Serial.printf("[BTN ADC] raw=%d | decoded=%s\n", adc, buttonName(rawBtn));
  }

  if (rawBtn != lastRawBtn) {
    lastDebounceMs = now;
    lastRawBtn = rawBtn;
  }

  if ((now - lastDebounceMs) >= DEBOUNCE_MS) {
    if (rawBtn != stableBtn) {
      stableBtn = rawBtn;
      if (stableBtn != BTN_NONE) {
        Serial.printf("[BTN] Pressed: %s | ADC raw=%d\n", buttonName(stableBtn), adc);
        btnPressedAtMs = now;
        btnRepeatAtMs  = now;
        dispatchButton(stableBtn);
      }
    } else if (stableBtn == BTN_UP || stableBtn == BTN_DOWN) {
      if (currentScreen == SCR_DOSE_SETUP && isEditingValue && menuCursor >= 1 && menuCursor <= 3) {
        if ((now - btnPressedAtMs) >= REPEAT_DELAY_MS && (now - btnRepeatAtMs) >= REPEAT_RATE_MS) {
          btnRepeatAtMs = now;
          dispatchButton(stableBtn);
        }
      }
    }
  }
}

const char *buttonName(ButtonId btn) {
  switch (btn) {
    case BTN_LEFT:  return "LEFT (Back)";
    case BTN_RIGHT: return "RIGHT / LIGHT (Enter)";
    case BTN_UP:    return "UP (Increment)";
    case BTN_DOWN:  return "DOWN (Decrement)";
    default:        return "NONE";
  }
}

// ---------------- Web Server Route Handlers ----------------
void setupWebServer() {
  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html", INDEX_HTML);
  });

  server.on("/api/state", HTTP_GET, []() {
    const char *stNames[]  = {"IDLE", "PRIMING IN", "PRIMING OUT", "DOSING BOTTLE", "INTERVAL PAUSE", "BATCH COMPLETE"};
    const char *scrNames[] = {"MAIN MENU", "PRIMING MODE", "DOSING SETUP", "DOSING ACTIVE"};
    char json[540];
    snprintf(json, sizeof(json),
      "{\"state\":%u,\"stateName\":\"%s\",\"screenName\":\"%s\",\"canEdit\":%s,\"ota\":%s,"
      "\"activeLiquid\":\"%s\",\"primeRpm\":%u,\"primeDirCW\":%s,\"doseDirCW\":%s,\"totalBottles\":%lu,"
      "\"accel\":%u,\"decel\":%u,\"mapVolLow\":%.1f,\"mapRpmLow\":%u,\"mapVolHigh\":%.1f,\"mapRpmHigh\":%u}",
      (uint8_t)runState,
      stNames[(uint8_t)runState],
      scrNames[(uint8_t)currentScreen],
      isWebEditAllowed() ? "true" : "false",
      otaInProgress ? "true" : "false",
      presets[selectedPresetIdx].name,
      sysCfg.primeRpm,
      sysCfg.primeDirCW ? "true" : "false",
      sysCfg.doseDirCW ? "true" : "false",
      (unsigned long)totalFilledBottles,
      sysCfg.accelRpmPerSec,
      sysCfg.decelRpmPerSec,
      sysCfg.mapVolLow,
      sysCfg.mapRpmLow,
      sysCfg.mapVolHigh,
      sysCfg.mapRpmHigh
    );
    server.send(200, "application/json", json);
  });

  server.on("/api/presets", HTTP_GET, []() {
    String out = "[";
    for (int i = 0; i < MAX_PRESETS; i++) {
      if (i > 0) out += ",";
      uint16_t autoRpm = calcRpmForVolume(presets[i].defaultVolMl);
      presets[i].rpm = autoRpm;
      char item[160];
      snprintf(item, sizeof(item),
        "{\"used\":%s,\"name\":\"%s\",\"vol\":%.1f,\"btl\":%u,\"pause\":%.1f,\"rpm\":%u,\"spml\":%.2f}",
        presets[i].used ? "true" : "false",
        presets[i].name,
        presets[i].defaultVolMl,
        presets[i].defaultBottles,
        presets[i].defaultPauseSec,
        autoRpm,
        presets[i].stepsPerMl
      );
      out += item;
    }
    out += "]";
    server.send(200, "application/json", out);
  });

  server.on("/api/sys", HTTP_POST, []() {
    if (!isWebEditAllowed()) {
      server.send(403, "application/json", "{\"ok\":false,\"msg\":\"Locked: Exit Dosing Mode or OTA to edit\"}");
      return;
    }
    if (server.hasArg("primeRpm"))   sysCfg.primeRpm       = clampRpmValue(server.arg("primeRpm").toInt());
    if (server.hasArg("primeDir"))   sysCfg.primeDirCW     = (server.arg("primeDir").toInt() == 1);
    if (server.hasArg("doseDir"))    sysCfg.doseDirCW      = (server.arg("doseDir").toInt() == 1);
    if (server.hasArg("accel"))      sysCfg.accelRpmPerSec = clampRateValue(server.arg("accel").toInt());
    if (server.hasArg("decel"))      sysCfg.decelRpmPerSec = clampRateValue(server.arg("decel").toInt());
    if (server.hasArg("mapVolLow"))  sysCfg.mapVolLow      = server.arg("mapVolLow").toFloat();
    if (server.hasArg("mapRpmLow"))  sysCfg.mapRpmLow      = clampRpmValue(server.arg("mapRpmLow").toInt());
    if (server.hasArg("mapVolHigh")) sysCfg.mapVolHigh     = server.arg("mapVolHigh").toFloat();
    if (server.hasArg("mapRpmHigh")) sysCfg.mapRpmHigh     = clampRpmValue(server.arg("mapRpmHigh").toInt());

    for (int i = 0; i < MAX_PRESETS; i++) {
      presets[i].rpm = calcRpmForVolume(presets[i].defaultVolMl);
    }

    saveAllToFlash();
    syncRampToStm();

    if (isPrimingActive()) {
      bool activeDirCW = (runState == STATE_PRIMING_IN) ? sysCfg.primeDirCW : !sysCfg.primeDirCW;
      char buf[24];
      snprintf(buf, sizeof(buf), "D,%d", activeDirCW ? 1 : 0);
      sendStmCmd(buf);
      snprintf(buf, sizeof(buf), "V,%u", sysCfg.primeRpm);
      sendStmCmd(buf);
    }
    lcdDirty = true;
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/preset/clear_all", HTTP_POST, []() {
    if (!isWebEditAllowed()) {
      server.send(403, "application/json", "{\"ok\":false,\"msg\":\"Locked: Exit Dosing Mode or OTA to edit\"}");
      return;
    }
    for (int i = 0; i < MAX_PRESETS; i++) {
      presets[i].used = false;
    }
    saveAllToFlash();
    lcdDirty = true;
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/preset/save", HTTP_POST, []() {
    if (!isWebEditAllowed()) {
      server.send(403, "application/json", "{\"ok\":false,\"msg\":\"Locked: Exit Dosing Mode or OTA to edit\"}");
      return;
    }

    int slot = server.arg("slot").toInt();
    if (slot < 0 || slot >= MAX_PRESETS) {
      server.send(400, "application/json", "{\"ok\":false}");
      return;
    }

    presets[slot].used = true;
    String cleanName = server.arg("name");
    cleanName.replace("\"", "");
    strncpy(presets[slot].name, cleanName.c_str(), 12);
    presets[slot].name[12] = '\0';
    presets[slot].defaultVolMl    = server.arg("vol").toFloat();
    presets[slot].defaultBottles  = (uint16_t)server.arg("btl").toInt();
    presets[slot].defaultPauseSec = server.arg("pause").toFloat();
    presets[slot].rpm             = calcRpmForVolume(presets[slot].defaultVolMl);
    presets[slot].stepsPerMl      = server.arg("spml").toFloat();

    saveAllToFlash();
    if (selectedPresetIdx == slot) {
      loadPresetIntoJob((uint8_t)slot);
    }
    lcdDirty = true;
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/preset/add", HTTP_POST, []() {
    if (!isWebEditAllowed()) {
      server.send(403, "application/json", "{\"ok\":false,\"msg\":\"Locked: Exit Dosing Mode or OTA to edit\"}");
      return;
    }

    int freeSlot = -1;
    for (int i = 0; i < MAX_PRESETS; i++) {
      if (!presets[i].used) {
        freeSlot = i;
        break;
      }
    }

    if (freeSlot == -1) {
      server.send(400, "application/json", "{\"ok\":false,\"msg\":\"All 12 preset slots are full.\"}");
      return;
    }

    char defaultName[13];
    snprintf(defaultName, sizeof(defaultName), "Liquid %d", freeSlot + 1);
    uint16_t autoRpm = calcRpmForVolume(10.0f);
    presets[freeSlot] = LiquidPreset{true, "", 10.0f, 10, 2.0f, autoRpm, 1951.0f};
    strncpy(presets[freeSlot].name, defaultName, 12);
    presets[freeSlot].name[12] = '\0';

    saveAllToFlash();
    lcdDirty = true;
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/preset/delete", HTTP_POST, []() {
    if (!isWebEditAllowed()) {
      server.send(403, "application/json", "{\"ok\":false,\"msg\":\"Locked: Exit Dosing Mode or OTA to edit\"}");
      return;
    }

    int slot = server.arg("slot").toInt();
    if (countActivePresets() <= 1) {
      server.send(400, "application/json", "{\"ok\":false,\"msg\":\"At least 1 preset must remain in the table.\"}");
      return;
    }

    if (slot >= 0 && slot < MAX_PRESETS) {
      presets[slot].used = false;
      if (selectedPresetIdx == slot) {
        loadPresetIntoJob((uint8_t)getNextUsedPreset(slot, 1));
      }
      saveAllToFlash();
      lcdDirty = true;
    }
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.begin();
}

// ---------------- ArduinoOTA Setup ----------------
void setupOta() {
  ArduinoOTA.setHostname("pump");
  // Uncomment to require an OTA password:
  // ArduinoOTA.setPassword("dfa-pump-ota");

  ArduinoOTA.onStart([]() {
    otaInProgress = true;
    stopAllPump(false);
    printLcdRow(0, "OTA UPDATE");
    printLcdRow(1, "Starting...");
    Serial.println("[OTA] Start");
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    int pct = (total > 0) ? (int)((progress * 100U) / total) : 0;
    char line1[17];
    snprintf(line1, sizeof(line1), "Progress: %3d%%", pct);
    printLcdRow(1, line1);
  });

  ArduinoOTA.onEnd([]() {
    otaInProgress = false;
    printLcdRow(0, "OTA COMPLETE");
    printLcdRow(1, "Rebooting...");
    Serial.println("[OTA] End");
  });

  ArduinoOTA.onError([](ota_error_t error) {
    otaInProgress = false;
    lcdDirty = true;
    Serial.printf("[OTA] Error[%u]\n", error);
  });

  ArduinoOTA.begin();
  Serial.println("[OTA] Ready (hostname: pump.local)");
}

// ---------------- Setup & Main Loop ----------------
void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, STM_RX, STM_TX);

  analogReadResolution(12);
  analogSetPinAttenuation(BTN_ADC_PIN, ADC_11db);

  initDefaultStorage();

  Wire.begin(LCD_SDA, LCD_SCL);
  lcd.init();
  lcd.backlight();

  printLcdRow(0, "DFA PUMP SYSTEM");
  printLcdRow(1, "WiFi Starting...");

  sendStmCmd("X");
  syncRampToStm();

  WiFi.mode(WIFI_STA);
  WiFiManager wm;
  wm.setConfigPortalTimeout(180);

  bool connected = wm.autoConnect("PeristalticPump-AP");
  if (!connected) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("PeristalticPump-AP");
  }

  if (MDNS.begin("pump")) {
    MDNS.addService("http", "tcp", 80);
    Serial.println("mDNS started: http://pump.local");
  }

  setupOta();
  setupWebServer();
  changeScreen(SCR_MAIN_MENU, 0);
}

void loop() {
  ArduinoOTA.handle();
  if (otaInProgress) {
    delay(2);
    return;
  }

  server.handleClient();
  uint32_t now = millis();

  // 1. Poll ACEBOTT 4-Button Analog Module (S, V, G)
  pollAnalogButtons(now);

  // 2. Parse STM32 Telemetry ("C,<steps>,<mode>" and "DONE,<steps>")
  while (Serial2.available()) {
    char c = Serial2.read();
    if (c == '\n' || c == '\r') {
      if (stmRxIdx > 0) {
        stmRxBuf[stmRxIdx] = '\0';
        if (strncmp(stmRxBuf, "C,", 2) == 0) {
          liveSteps = atol(stmRxBuf + 2);
          lcdDirty = true;
        }
        else if (strncmp(stmRxBuf, "DONE,", 5) == 0) {
          liveSteps = targetBottleSteps;
          if (runState == STATE_DOSING_PUMPING) {
            totalFilledBottles++;
            if (currentBottle < jobTotalBottles) {
              runState = STATE_DOSING_PAUSED;
              pauseStartMs = millis();
            } else {
              runState = STATE_DOSING_COMPLETE;
              menuCursor = 0;
            }
          }
          lcdDirty = true;
        }
        stmRxIdx = 0;
      }
    } else if (stmRxIdx < sizeof(stmRxBuf) - 1) {
      stmRxBuf[stmRxIdx++] = c;
    }
  }

  // 3. Handle Inter-Bottle Pause Countdown in Batch Dosing Mode
  if (runState == STATE_DOSING_PAUSED) {
    uint32_t pauseMs = (uint32_t)(jobPauseSec * 1000.0f);
    if (now - pauseStartMs >= pauseMs) {
      currentBottle++;
      startSingleBottleDose();
    } else if (now - lastLcdRefreshMs >= 150) {
      lcdDirty = true;
    }
  }

  // 4. Refresh LCD at ~8 Hz
  if (lcdDirty && (now - lastLcdRefreshMs >= 120)) {
    lastLcdRefreshMs = now;
    lcdDirty = false;
    renderLcd();
  }
}