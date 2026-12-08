#include "motors.h"

#ifdef ARDUINO
#include <math.h>

#if !defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3
#error "This firmware needs the arduino-esp32 core 3.x (LEDC pin-based API). Tested with 3.1.3."
#endif

// Each wheel is one L298N channel. Two ways to wire it, chosen by MOTOR_EN_WIRED in config.h:
//  * true : IN1/IN2 pick the direction and EN carries the PWM. The L298N only drives its motor while EN is high, so
//    EN is the safety gate: forced low first at boot, dropped to zero BEFORE any direction change, cleared first on stop.
//  * false (as built): the EN jumper is fitted, so EN is always high and the PWM goes on the IN pin of the direction of
//    travel while the other IN stays LOW. Both LOW stops the wheel. Nothing gates the driver in this mode, so the IN pins
//    are forced LOW first thing at boot and the wheels must be off the ground until the stop behaviour is proven.

namespace {
float g_target[W_COUNT] = {0, 0, 0, 0};   // requested speed per wheel, -1..1
float g_applied[W_COUNT] = {0, 0, 0, 0};  // what the pins currently output (after slew limiting)
int8_t g_dir[W_COUNT] = {0, 0, 0, 0};     // direction currently driven: -1, 0, +1
int8_t g_lastMove[W_COUNT] = {0, 0, 0, 0};          // direction each wheel last moved (for the reversal pause)
float g_sinceZero[W_COUNT] = {9, 9, 9, 9};          // seconds each wheel has been at zero
bool g_ready = false;
HoldParams g_holdParams;                        // live heading-hold tuning (see HoldParams)
volatile float g_straightScale = STRAIGHT_SCALE;  // bench override of the straight-driving power
volatile float g_holdC = 0.0f;                    // heading-PID output, applied to the wheel speeds after the ramp
volatile float g_rampDownX = MOTOR_RAMP_DOWN_X;  // bench override of the slow-down ramp factor
volatile float g_turnInner = TURN_INNER_SPEED;  // bench override of the inside-wheel speed in manual left/right

constexpr uint32_t kMaxDuty = (1u << MOTOR_PWM_BITS) - 1;

// Maps a speed in [0, 1] to a duty. Below the dead-zone threshold the GA25-370 would only hum and
// heat, so tiny commands are treated as zero and everything above is rescaled to start at MOTOR_MIN_DUTY.
uint32_t speedToDuty(float speedAbs) {
  if (speedAbs < 0.02f) return 0;
  const float d = MOTOR_MIN_DUTY + (1.0f - MOTOR_MIN_DUTY) * fminf(speedAbs, 1.0f);
  return (uint32_t)(d * kMaxDuty + 0.5f);
}

// EN-wired mode: the IN pins are plain GPIOs.
void setDirection(int w, int8_t dir) {
  digitalWrite(PIN_MOTOR_IN1[w], dir > 0 ? HIGH : LOW);
  digitalWrite(PIN_MOTOR_IN2[w], dir < 0 ? HIGH : LOW);
  g_dir[w] = dir;
}

// Jumpered-EN mode: both IN pins are PWM outputs.
void writeIn(int w, int8_t dir, uint32_t duty) {
  const InDuty d = inPwmDuties(dir, duty);
  // the pin that is going quiet is written first, so both are never high together
  if (dir > 0) {
    ledcWrite(PIN_MOTOR_IN2[w], d.in2);
    ledcWrite(PIN_MOTOR_IN1[w], d.in1);
  } else {
    ledcWrite(PIN_MOTOR_IN1[w], d.in1);
    ledcWrite(PIN_MOTOR_IN2[w], d.in2);
  }
}

void writeWheel(int w, float speed) {
  if (!g_ready) return;
  if (WHEEL_INVERT[w]) speed = -speed;
  const uint32_t duty = speedToDuty(fabsf(speed));
  const int8_t dir = duty == 0 ? 0 : (speed >= 0 ? 1 : -1);
  if (!MOTOR_EN_WIRED) {
    writeIn(w, dir, duty);
    g_dir[w] = dir;
    return;
  }
  if (dir == 0) {
    ledcWrite(PIN_MOTOR_EN[w], 0);  // gate first ...
    setDirection(w, 0);             // ... then release the direction pins
    return;
  }
  if (dir != g_dir[w]) {
    ledcWrite(PIN_MOTOR_EN[w], 0);  // never flip direction while the driver is enabled
    setDirection(w, dir);
  }
  ledcWrite(PIN_MOTOR_EN[w], duty);
}
}  // namespace

void motorsBegin() {
  // Step 1: plain GPIO, LOW, ENABLE LINES FIRST (when they are wired). This is the "motors off at boot" guarantee.
  if (MOTOR_EN_WIRED) {
    for (int w = 0; w < W_COUNT; w++) {
      pinMode(PIN_MOTOR_EN[w], OUTPUT);
      digitalWrite(PIN_MOTOR_EN[w], LOW);
    }
  }
  for (int w = 0; w < W_COUNT; w++) {
    pinMode(PIN_MOTOR_IN1[w], OUTPUT);
    digitalWrite(PIN_MOTOR_IN1[w], LOW);
    pinMode(PIN_MOTOR_IN2[w], OUTPUT);
    digitalWrite(PIN_MOTOR_IN2[w], LOW);
  }
  // Step 2: hand the PWM pins to the peripheral, starting at duty 0 (EN pins, or the IN pins when EN is jumpered).
  for (int w = 0; w < W_COUNT; w++) {
    if (MOTOR_EN_WIRED) {
      ledcAttach(PIN_MOTOR_EN[w], MOTOR_PWM_HZ, MOTOR_PWM_BITS);
      ledcWrite(PIN_MOTOR_EN[w], 0);
    } else {
      ledcAttach(PIN_MOTOR_IN1[w], MOTOR_PWM_HZ, MOTOR_PWM_BITS);
      ledcWrite(PIN_MOTOR_IN1[w], 0);
      ledcAttach(PIN_MOTOR_IN2[w], MOTOR_PWM_HZ, MOTOR_PWM_BITS);
      ledcWrite(PIN_MOTOR_IN2[w], 0);
    }
  }
  g_ready = true;
  motorsStop();
}

void motorsSetWheels(const float target[W_COUNT]) {
  for (int w = 0; w < W_COUNT; w++) {
    float v = target[w];
    if (!isfinite(v)) v = 0;  // a NaN must never become full speed
    g_target[w] = constrain(v, -1.0f, 1.0f) * WHEEL_TRIM[w];
  }
  g_holdC = 0.0f;  // only motorsDrive() sets a correction
}

void motorsDrive(float throttle, float turn, float limit, float manualPower, float holdCorr) {
  WheelSpeeds s = manualPower > 0.0f ? mixSkidSteerManual(throttle, turn, limit, manualPower, g_turnInner, g_straightScale)
                                     : mixSkidSteer(throttle, turn, limit);
  const float t[W_COUNT] = {s.fl, s.fr, s.rl, s.rr};
  motorsSetWheels(t);
  // The heading-PID correction is applied in motorsUpdate(), on the ramped speeds, so it also steers while the rover slows down.
  if (manualPower > 0.0f && isfinite(holdCorr)) g_holdC = constrain(holdCorr, -HoldParams::ABS_MAX_C, HoldParams::ABS_MAX_C);
}

void motorsSetTurnInner(float v) {
  if (isfinite(v)) g_turnInner = constrain(v, -1.0f, 1.0f);
}

float motorsTurnInner() { return g_turnInner; }

void motorsSetStraightScale(float x) {
  if (isfinite(x)) g_straightScale = constrain(x, 0.3f, 1.0f);
}

float motorsStraightScale() { return g_straightScale; }

void motorsSetRampDown(float x) {
  if (isfinite(x)) g_rampDownX = constrain(x, 0.2f, 10.0f);
}

float motorsRampDown() { return g_rampDownX; }

void holdSetParams(const HoldParams& p) { g_holdParams = p.sanitized(); }

HoldParams holdGetParams() { return g_holdParams; }

void motorsStop() {
  for (int w = 0; w < W_COUNT; w++) {
    if (g_applied[w] != 0.0f) {  // it was moving: the reversal pause counts from now
      g_lastMove[w] = g_applied[w] > 0 ? 1 : -1;
      g_sinceZero[w] = 0;
    }
    g_target[w] = 0;
    g_applied[w] = 0;
    writeWheel(w, 0);
  }
  g_holdC = 0.0f;
}

void motorsUpdate(float dt) {
  if (!(dt > 0) || dt > 0.2f) dt = 0.01f;
  const float step = MOTOR_RAMP_PER_S * dt;
  float out[W_COUNT];
  for (int w = 0; w < W_COUNT; w++) {
    // A reversal passes through zero and pauses there (REVERSE_PAUSE_S) before the opposite PWM starts.
    const float tgt = reverseGate(g_target[w], g_applied[w], g_lastMove[w], g_sinceZero[w], REVERSE_PAUSE_S);
    const float diff = tgt - g_applied[w];
    // Ramp only when speeding up; a reduction toward zero is applied at 3x the rate so a "stop"
    // from a joystick is crisp but never an instant current spike from full-speed reversal.
    const bool slowing = fabsf(tgt) < fabsf(g_applied[w]);
    const float lim = slowing ? step * g_rampDownX : step;
    if (fabsf(diff) <= lim) g_applied[w] = tgt;
    else g_applied[w] += diff > 0 ? lim : -lim;
    if (g_applied[w] != 0.0f) {
      g_lastMove[w] = g_applied[w] > 0 ? 1 : -1;
      g_sinceZero[w] = 0;
    } else {
      g_sinceZero[w] += dt;
    }
    out[w] = g_applied[w];
  }
  // Heading PID: differential on top of the ramped speeds (a no-op unless it is straight manual driving or its slow-down).
  const WheelSpeeds hs = applyHold(WheelSpeeds{out[W_FL], out[W_FR], out[W_RL], out[W_RR]}, g_holdC);
  const float fin[W_COUNT] = {hs.fl, hs.fr, hs.rl, hs.rr};
  for (int w = 0; w < W_COUNT; w++) writeWheel(w, fin[w]);
}

bool motorsStopped() {
  for (int w = 0; w < W_COUNT; w++) {
    if (g_applied[w] != 0.0f || g_target[w] != 0.0f) return false;
  }
  return true;
}

void motorsGetApplied(float out[W_COUNT]) {
  for (int w = 0; w < W_COUNT; w++) out[w] = g_applied[w];
}
#endif
