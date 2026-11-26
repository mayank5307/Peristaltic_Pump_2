// STM32 Blue Pill (STM32F103C8T6) - Step Counter with Smooth Accel & Decel Ramping
// Hard-capped at 200 RPM max.
// Core: Roger Clark / Maple STM32F1

#include <Arduino.h>
#include <math.h>

#define PUL_PIN  PB12
#define DIR_PIN  PB13
#define ENA_PIN  PB14
#define LED_PIN  PC13

// On Maple STM32F1 core, Serial2 is pre-instantiated on PA3 (RX2) and PA2 (TX2)
#define SerialESP Serial2

// Maple HardwareTimer takes the timer number (2 = TIM2)
HardwareTimer stepTimer(2);

const uint32_t STEPS_PER_REV = 1600; // Match DM542 DIP switches (1/8 microstepping)
const uint16_t MAX_RPM_LIMIT = 200;  // Strict 200 RPM ceiling
const float    MIN_START_RPM = 15.0f;// Smooth pickup/brake floor speed

enum MotionMode : uint8_t {
  MOTION_IDLE = 0,
  MOTION_CONTINUOUS,
  MOTION_CONTINUOUS_STOPPING,
  MOTION_TARGET_DOSE
};

volatile MotionMode motionMode = MOTION_IDLE;
volatile bool dirCW = true;
volatile bool stepPinActive = false;
volatile int32_t stepCount = 0;
volatile int32_t stepsRemaining = 0;
volatile bool doseCompletedFlag = false;

// Pre-computed timer half-period updated by ramp loop and applied safely in ISR
volatile uint32_t activeHalfPeriodUs = 1000;
volatile uint32_t nextHalfPeriodUs   = 1000;

uint16_t targetRPM      = 120;
uint16_t accelRpmPerSec = 150; // Ramp-up rate (RPM/s)
uint16_t decelRpmPerSec = 150; // Brake rate (RPM/s)
float    currentRpmF    = MIN_START_RPM;

char cmdBuf[64];
uint8_t cmdIdx = 0;
uint32_t lastReportMs = 0;
uint32_t lastRampUs   = 0;

uint16_t clampRpm(int rpm) {
  if (rpm < 1) return 1;
  if (rpm > MAX_RPM_LIMIT) return MAX_RPM_LIMIT;
  return (uint16_t)rpm;
}

uint16_t clampRate(int rate) {
  if (rate < 10) return 10;
  if (rate > 1000) return 1000;
  return (uint16_t)rate;
}

uint32_t rpmFloatToHalfPeriodUs(float rpm) {
  if (rpm < 1.0f) rpm = 1.0f;
  if (rpm > (float)MAX_RPM_LIMIT) rpm = (float)MAX_RPM_LIMIT;
  uint32_t hp = (uint32_t)(30000000.0f / (rpm * (float)STEPS_PER_REV));
  return (hp < 20) ? 20 : hp;
}

void stopMotionInternal() {
  motionMode = MOTION_IDLE;
  stepTimer.pause();
  stepPinActive = false;
  digitalWrite(PUL_PIN, HIGH);
  digitalWrite(LED_PIN, HIGH);
}

void onStepTimer() {
  if (motionMode == MOTION_IDLE) return;

  stepPinActive = !stepPinActive;
  digitalWrite(PUL_PIN, stepPinActive ? LOW : HIGH);

  if (stepPinActive) {
    if (motionMode == MOTION_CONTINUOUS || motionMode == MOTION_CONTINUOUS_STOPPING) {
      stepCount += dirCW ? 1 : -1;
    } 
    else if (motionMode == MOTION_TARGET_DOSE) {
      stepCount++;
      stepsRemaining--;
      if (stepsRemaining <= 0) {
        stopMotionInternal();
        doseCompletedFlag = true;
        return;
      }
    }
  } else {
    // Apply updated ramp period cleanly at the falling edge
    uint32_t nhp = nextHalfPeriodUs;
    if (nhp != activeHalfPeriodUs) {
      activeHalfPeriodUs = nhp;
      stepTimer.setPeriod(nhp);
    }
  }
}

// Updates velocity profile every 2 ms (500 Hz)
void updateVelocityRamp() {
  uint32_t nowUs = micros();
  uint32_t dtUs  = nowUs - lastRampUs;
  if (dtUs < 2000) return; // 2 ms tick
  lastRampUs = nowUs;

  MotionMode modeSnap = motionMode;
  if (modeSnap == MOTION_IDLE) return;

  float dtSec = dtUs * 1.0e-6f;
  float startFloor = (targetRPM < MIN_START_RPM) ? (float)targetRPM : MIN_START_RPM;

  if (modeSnap == MOTION_CONTINUOUS) {
    if (currentRpmF < (float)targetRPM) {
      currentRpmF += (float)accelRpmPerSec * dtSec;
      if (currentRpmF > (float)targetRPM) currentRpmF = (float)targetRPM;
    } else if (currentRpmF > (float)targetRPM) {
      currentRpmF -= (float)decelRpmPerSec * dtSec;
      if (currentRpmF < (float)targetRPM) currentRpmF = (float)targetRPM;
    }
    nextHalfPeriodUs = rpmFloatToHalfPeriodUs(currentRpmF);
  }
  else if (modeSnap == MOTION_CONTINUOUS_STOPPING) {
    currentRpmF -= (float)decelRpmPerSec * dtSec;
    if (currentRpmF <= MIN_START_RPM) {
      noInterrupts();
      stopMotionInternal();
      interrupts();
      return;
    }
    nextHalfPeriodUs = rpmFloatToHalfPeriodUs(currentRpmF);
  }
  else if (modeSnap == MOTION_TARGET_DOSE) {
    noInterrupts();
    int32_t done = stepCount;
    int32_t rem  = stepsRemaining;
    interrupts();

    float revDone = (float)done / (float)STEPS_PER_REV;
    float revRem  = (float)rem  / (float)STEPS_PER_REV;

    float v0Sq   = startFloor * startFloor;
    float rpmAcc = sqrtf(v0Sq + 120.0f * (float)accelRpmPerSec * revDone);
    float rpmDec = sqrtf(v0Sq + 120.0f * (float)decelRpmPerSec * revRem);

    float cmdRpm = (float)targetRPM;
    if (rpmAcc < cmdRpm) cmdRpm = rpmAcc;
    if (rpmDec < cmdRpm) cmdRpm = rpmDec;
    if (cmdRpm < startFloor) cmdRpm = startFloor;

    currentRpmF = cmdRpm;
    nextHalfPeriodUs = rpmFloatToHalfPeriodUs(currentRpmF);
  }
}

void sendTelemetry() {
  noInterrupts();
  int32_t snapSteps = stepCount;
  uint8_t snapMode  = (uint8_t)motionMode;
  interrupts();

  SerialESP.print("C,");
  SerialESP.print(snapSteps);
  SerialESP.print(",");
  SerialESP.println(snapMode);
}

void handleCommand(char *cmd) {
  if (strncmp(cmd, "S,", 2) == 0) {
    int run = atoi(cmd + 2);
    if (run == 1) {
      float startFloor = (targetRPM < MIN_START_RPM) ? (float)targetRPM : MIN_START_RPM;
      currentRpmF = startFloor;
      uint32_t initHp = rpmFloatToHalfPeriodUs(currentRpmF);

      digitalWrite(DIR_PIN, dirCW ? HIGH : LOW);
      digitalWrite(LED_PIN, LOW);

      stepTimer.pause();
      noInterrupts();
      activeHalfPeriodUs = initHp;
      nextHalfPeriodUs   = initHp;
      motionMode         = MOTION_CONTINUOUS;
      interrupts();

      lastRampUs = micros();
      stepTimer.setPeriod(initHp);
      stepTimer.setCount(0);
      stepTimer.resume();
    } else {
      if (motionMode == MOTION_CONTINUOUS && currentRpmF > MIN_START_RPM) {
        lastRampUs = micros();
        motionMode = MOTION_CONTINUOUS_STOPPING;
      } else {
        noInterrupts();
        stopMotionInternal();
        interrupts();
      }
    }
    sendTelemetry();
  }
  else if (strncmp(cmd, "X", 1) == 0) {
    noInterrupts();
    stopMotionInternal();
    interrupts();
    sendTelemetry();
  }
  else if (strncmp(cmd, "V,", 2) == 0) {
    targetRPM = clampRpm(atoi(cmd + 2));
  }
  else if (strncmp(cmd, "D,", 2) == 0) {
    dirCW = (atoi(cmd + 2) == 1);
    digitalWrite(DIR_PIN, dirCW ? HIGH : LOW);
  }
  else if (strncmp(cmd, "A,", 2) == 0) {
    char *tok = strtok(cmd + 2, ",");
    if (tok) accelRpmPerSec = clampRate(atoi(tok));
    tok = strtok(NULL, ",");
    if (tok) decelRpmPerSec = clampRate(atoi(tok));
  }
  else if (strncmp(cmd, "M,", 2) == 0) {
    char *tok = strtok(cmd + 2, ",");
    int32_t totalSteps = tok ? atol(tok) : 0;
    tok = strtok(NULL, ",");
    uint16_t doseRpm = tok ? clampRpm(atoi(tok)) : 120;
    tok = strtok(NULL, ",");
    bool doseDir = tok ? (atoi(tok) == 1) : true;
    tok = strtok(NULL, ",");
    if (tok) accelRpmPerSec = clampRate(atoi(tok));
    tok = strtok(NULL, ",");
    if (tok) decelRpmPerSec = clampRate(atoi(tok));

    if (totalSteps > 0) {
      stepTimer.pause();
      dirCW     = doseDir;
      targetRPM = doseRpm;
      digitalWrite(DIR_PIN, dirCW ? HIGH : LOW);
      digitalWrite(LED_PIN, LOW);

      float startFloor = (targetRPM < MIN_START_RPM) ? (float)targetRPM : MIN_START_RPM;
      currentRpmF = startFloor;
      uint32_t initHp = rpmFloatToHalfPeriodUs(currentRpmF);

      noInterrupts();
      stepCount          = 0;
      stepsRemaining     = totalSteps;
      doseCompletedFlag  = false;
      activeHalfPeriodUs = initHp;
      nextHalfPeriodUs   = initHp;
      motionMode         = MOTION_TARGET_DOSE;
      interrupts();

      lastRampUs = micros();
      stepTimer.setPeriod(initHp);
      stepTimer.setCount(0);
      stepTimer.resume();
      sendTelemetry();
    }
  }
  else if (cmd[0] == 'Z') {
    noInterrupts();
    stepCount = 0;
    interrupts();
    sendTelemetry();
  }
}

void setup() {
  pinMode(PUL_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(DIR_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(ENA_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(LED_PIN, OUTPUT);

  digitalWrite(PUL_PIN, HIGH);
  digitalWrite(DIR_PIN, HIGH);
  digitalWrite(ENA_PIN, HIGH);
  digitalWrite(LED_PIN, HIGH);

  SerialESP.begin(115200);

  stepTimer.pause();
  uint32_t initHp = rpmFloatToHalfPeriodUs(MIN_START_RPM);
  stepTimer.setPeriod(initHp);
  stepTimer.setCompare(TIMER_CH1, 1);
  stepTimer.attachInterrupt(TIMER_CH1, onStepTimer);
  stepTimer.refresh();
}

void loop() {
  while (SerialESP.available()) {
    char c = SerialESP.read();
    if (c == '\n' || c == '\r') {
      if (cmdIdx > 0) {
        cmdBuf[cmdIdx] = '\0';
        handleCommand(cmdBuf);
        cmdIdx = 0;
      }
    } else if (cmdIdx < sizeof(cmdBuf) - 1) {
      cmdBuf[cmdIdx++] = c;
    }
  }

  updateVelocityRamp();

  if (doseCompletedFlag) {
    doseCompletedFlag = false;
    noInterrupts();
    int32_t finalSteps = stepCount;
    interrupts();
    SerialESP.print("DONE,");
    SerialESP.println(finalSteps);
  }

  if (motionMode != MOTION_IDLE && (millis() - lastReportMs >= 150)) {
    lastReportMs = millis();
    sendTelemetry();
  }
}