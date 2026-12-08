#pragma once
// Motors: four independent L298N channels (IN1/IN2 = direction, EN = PWM speed), skid-steer mixing,
// slew-rate limiting and an immediate stop.
//
// The top half (mixSkidSteer) is plain C++ and unit-tested on a laptop; the part under #ifdef ARDUINO drives the pins.
#include <math.h>
#include "config.h"

//
// Skid-steer mixing. `throttle` and `turn` are in [-1, 1]; positive turn = clockwise
// (a right turn). The left wheels run faster than the right ones to turn right.
// If the sum would exceed full scale, both sides are scaled down together so the turn
// radius is preserved instead of one side clipping.

struct WheelSpeeds {
  float fl = 0, fr = 0, rl = 0, rr = 0;  // -1..1
};

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline WheelSpeeds mixSkidSteer(float throttle, float turn, float limit = 1.0f) {
  // A NaN/inf command (a sensor or parsing bug upstream) must mean "stop", never "full speed".
  if (!isfinite(throttle)) throttle = 0.0f;
  if (!isfinite(turn)) turn = 0.0f;
  if (!isfinite(limit)) limit = 0.0f;
  throttle = clampf(throttle, -1.0f, 1.0f);
  turn = clampf(turn, -1.0f, 1.0f);
  float left = throttle + turn;
  float right = throttle - turn;
  const float m = fmaxf(fabsf(left), fabsf(right));
  if (m > 1.0f) {
    left /= m;
    right /= m;
  }
  limit = clampf(limit, 0.0f, 1.0f);
  WheelSpeeds w;
  w.fl = w.rl = left * limit;
  w.fr = w.rr = right * limit;
  return w;
}

// Manual driving (Dec 2026 bench findings: spinning with one side reversing stalls the rover; a weak mixed turn only hums).
//  * Mostly turn (|turn| >= |throttle|): a turn on the spot. The OUTSIDE wheels run forward at full `power`, the others run
//    at TURN_INNER_SPEED of it (positive = forward, 0 = stopped, negative = reversing: a true spin on the spot).
//  * Mostly throttle and no real turn (|turn| < 0.3): straight forward or back at full `power`.
//  * Both (a D-pad diagonal, a joystick within 45 degrees of straight): a normal arc, the two sides scaled so the faster one
//    is at full `power`; both sides go the same way.
// `innerSpeed` is TURN_INNER_SPEED unless the bench override (/api/tune) changes it at run time.
// Commands under 0.3 are ignored. `limit` only matters as a stop (0 = stopped). Auto mode keeps using mixSkidSteer.
inline WheelSpeeds mixSkidSteerManual(float throttle, float turn, float limit, float power, float innerSpeed = TURN_INNER_SPEED,
                                      float straightScale = 1.0f) {
  WheelSpeeds w;  // all stopped
  if (!isfinite(throttle) || !isfinite(turn) || !isfinite(limit) || !isfinite(power) || !isfinite(innerSpeed)) return w;
  if (limit <= 0.0f || power <= 0.0f) return w;
  const float at = fabsf(throttle), as = fabsf(turn);
  if (fmaxf(at, as) < 0.3f) return w;  // small nudges are ignored: only deliberate commands move the rover
  const float p = clampf(power, 0.0f, 1.0f);
  if (as >= at) {  // turn: outside wheels forward, inside wheels slow or stopped
    const float inner = clampf(innerSpeed, -1.0f, 1.0f) * p;  // negative = inside wheels reverse (a true spin)
    if (turn > 0.0f) {  // right: left side is the outside
      w.fl = w.rl = p;
      w.fr = w.rr = inner;
    } else {
      w.fr = w.rr = p;
      w.fl = w.rl = inner;
    }
  } else if (as < 0.3f) {  // straight
    // `straightScale` < 1 leaves headroom so the heading PID can speed one side up as well as slow the other down.
    const float sc = isfinite(straightScale) ? clampf(straightScale, 0.3f, 1.0f) : 1.0f;
    const float v = (throttle > 0.0f ? p : -p) * sc;
    w.fl = w.fr = w.rl = w.rr = v;
  } else {  // arc
    const WheelSpeeds m = mixSkidSteer(throttle, turn, 1.0f);
    // the slower side never drops below ARC_INNER_MIN_SPEED, in the direction of travel (bench: weak inside wheels just drag)
    const float dir = throttle > 0.0f ? 1.0f : -1.0f;
    const float floorV = dir * clampf(ARC_INNER_MIN_SPEED, 0.0f, 1.0f);
    float l = m.fl, r = m.fr;
    if (fabsf(l) < fabsf(r)) l = fabsf(floorV) > fabsf(l) ? floorV : l;
    else r = fabsf(floorV) > fabsf(r) ? floorV : r;
    w.fl = w.rl = l * p;
    w.fr = w.rr = r * p;
  }
  return w;
}

// Heading hold for straight manual driving. The wheels get the same command, but the motors, the load and the battery sag
// are never identical, so the rover veers. The gyro measures the yaw rate (clockwise positive, deg/s); the correction `c`
// (clockwise veer -> c > 0, counter-clockwise -> c < 0) is used by applyHold() to slow the side that is running away. At full
// power the only way to steer is to slow a side; straight driving therefore runs at STRAIGHT_SCALE so both directions work.
//   c = ff + kp * rate + ki * angle + kii * (integral of angle)
// `angle` is how far the rover has turned since the run began, so the hold also steers it BACK to the heading it started on.
// `ff` (feed-forward) is the correction the last run of the same direction (forward or back) ended with; the next run starts
// already compensated for the rover's steady lean instead of learning it again. Everything is live-tunable (/api/tune).
struct HoldParams {
  static constexpr float ABS_MAX_C = 0.80f;      // hard ceiling for maxC
  static constexpr float MAX_ERR_DEG = 40.0f;    // anti-windup of the angle term
  bool enabled = true;     // false: no correction at all (to measure the raw veer)
  bool ff = true;          // start a run with the learned trim, so the rover is already compensated when it starts to drift
  float kp = 0.120f;       // per deg/s of yaw rate (bench Dec 2026: 0.05 reacted too slowly; the rover steers weakly, ~8 deg/s per unit)
  float ki = 0.200f;       // per degree turned since the run began
  float kii = 0.080f;      // per degree-second: removes the steady angle error that kp and ki alone leave
  float maxC = 0.80f;      // the rover needs up to ~0.7 to go straight at full throttle on marble
  float settleS = 0.25f;   // let the ramp and the previous move finish before measuring
  // Out-of-range or non-finite values fall back to safe numbers: a typo can only weaken the hold.
  HoldParams sanitized() const {
    HoldParams o = *this;
    HoldParams d;
    o.kp = isfinite(kp) ? clampf(kp, 0.0f, 0.2f) : d.kp;
    o.ki = isfinite(ki) ? clampf(ki, 0.0f, 0.2f) : d.ki;
    o.kii = isfinite(kii) ? clampf(kii, 0.0f, 0.2f) : d.kii;
    o.maxC = isfinite(maxC) ? clampf(maxC, 0.0f, ABS_MAX_C) : d.maxC;
    o.settleS = isfinite(settleS) ? clampf(settleS, 0.0f, 2.0f) : d.settleS;
    return o;
  }
};

// Modes of the heading hold, reported in /api/status (hold.m): 0 = off (not a straight run), 1 = gyro closed loop,
// 2 = TRIM: the gyro is lost, so the correction the last healthy runs of this direction ended with is applied open loop.
enum HoldMode : uint8_t { HOLD_OFF = 0, HOLD_GYRO = 1, HOLD_TRIM = 2 };

struct HeadingHold {
  static constexpr float AVG_TAU_S = 0.5f;    // smoothing of the correction that is learned at the end of a run
  static constexpr float LEARN_MIN_S = 1.5f;  // shorter runs are not learned
  static constexpr float IMU_GRACE_S = 0.3f;  // a gyro dropout shorter than this is ridden out (the last correction is held)
  static constexpr float TRIM_FADE_S = 1.0f;  // the trim fades in over the start of a run: the natural drift grows with speed, so full trim while the wheels are still speeding up over-steers
  static constexpr float ANCHOR_KEEP_S = 60.0f;  // the remembered heading is forgotten after this long without driving
  void setParams(const HoldParams& p) { p_ = p.sanitized(); }
  const HoldParams& params() const { return p_; }
  // Call every control tick. `active`: straight manual driving right now (or its slow-down); `dir`: +1 forward, -1 back.
  // Gyro lost for longer than IMU_GRACE_S in the middle of a run: fall back to the learned trim (open loop) instead of
  // dropping the correction; when the gyro returns the angle reference restarts from there. Never produces NaN.
  float update(float dt, float yawRateDps, bool imuOk, bool active, int dir = 1) {
    if (!p_.enabled || !active || !isfinite(dt) || dt <= 0.0f) {
      endRun();
      if (isfinite(dt) && dt > 0.0f && (idle_ += dt) > ANCHOR_KEEP_S) err_ = 0.0f;  // nobody touched it for a minute: the heading may have changed
      return 0.0f;
    }
    idle_ = 0.0f;
    if (t_ == 0.0f) {  // a new run
      idx_ = dir >= 0 ? 0 : 1;
      avg_ = p_.ff ? clampf(trim_[idx_], -p_.maxC, p_.maxC) : 0.0f;
      lost_ = 0.0f;
      cleanRun_ = true;
    }
    t_ += dt;
    const bool gyroGood = imuOk && isfinite(yawRateDps);
    if (!gyroGood) {
      lost_ += dt;
      cleanRun_ = false;  // a run that had a gyro dropout is not used for learning
      if (lost_ <= IMU_GRACE_S) { mode_ = HOLD_GYRO; return c_; }  // short dropout: hold the last correction, freeze the integrals
      mode_ = HOLD_TRIM;
      c_ = clampf(trim_[idx_], -p_.maxC, p_.maxC);
      err_ = 0.0f; errI_ = 0.0f;  // the angle is unknown now: restart it when the gyro returns
      return c_;
    }
    lost_ = 0.0f;
    mode_ = HOLD_GYRO;
    const float ff = p_.ff ? trim_[idx_] * fminf(1.0f, t_ / TRIM_FADE_S) : 0.0f;
    if (t_ < p_.settleS) {
      c_ = clampf(ff, -p_.maxC, p_.maxC);
    } else {
      err_ = clampf(err_ + yawRateDps * dt, -HoldParams::MAX_ERR_DEG, HoldParams::MAX_ERR_DEG);
      errI_ += err_ * dt;
      if (p_.kii > 0.0f) errI_ = clampf(errI_, -p_.maxC / p_.kii, p_.maxC / p_.kii);  // anti-windup
      else errI_ = 0.0f;
      c_ = clampf(ff + p_.kp * yawRateDps + p_.ki * err_ + p_.kii * errI_, -p_.maxC, p_.maxC);
    }
    avg_ += (c_ - avg_) * fminf(1.0f, dt / AVG_TAU_S);
    return c_;
  }
  float correction() const { return c_; }
  float errorDeg() const { return err_; }
  // The heading the rover started on is the reference for every straight run until a deliberate turn, a disarm, a stall or a
  // minute of idling: the angle error carries over a stop, so a run starts by steering back to the anchor instead of
  // adding its own drift on top of the last one. Call this whenever the heading is changed on purpose.
  void breakAnchor() { err_ = 0.0f; errI_ = 0.0f; }
  HoldMode mode() const { return mode_; }
  float remembered(int dir) const { return trim_[dir >= 0 ? 0 : 1]; }
  void setTrim(float fwd, float back) { trim_[0] = fwd; trim_[1] = back; learned_[0] = learned_[1] = false; }  // tests / re-seeding
 private:
  void endRun() {
    // Learn the steady correction this direction needs, only from a clean (gyro healthy throughout) run of useful length.
    // The first run sets it; later runs blend in, so one slippery run cannot ruin the fallback trim.
    if (t_ >= LEARN_MIN_S && cleanRun_) {
      const float v = clampf(avg_, -p_.maxC, p_.maxC);
      trim_[idx_] = learned_[idx_] ? trim_[idx_] + 0.5f * (v - trim_[idx_]) : v;
      learned_[idx_] = true;
    }
    t_ = 0; errI_ = 0; c_ = 0; avg_ = 0; lost_ = 0; mode_ = HOLD_OFF;  // err_ stays: it is the anchor
  }
  HoldParams p_;
  float t_ = 0, err_ = 0, errI_ = 0, c_ = 0, avg_ = 0, lost_ = 0, idle_ = 0;
  float trim_[2] = {HOLD_TRIM_FWD_SEED, HOLD_TRIM_BACK_SEED};  // learned correction: [0] forward, [1] back (seeded, see config.h)
  bool learned_[2] = {false, false};
  bool cleanRun_ = true;
  HoldMode mode_ = HOLD_OFF;
  int idx_ = 0;
};

// Applies the heading-PID output `c` to the wheel speeds (all four equal, either direction), symmetrically: the side running
// away is slowed by c/2 and the other side sped up by c/2, so the two sides differ by c of their speed. c > 0 = veering
// clockwise, so going forward the LEFT side is slowed and the right one sped up; going backward the speeds are negative and
// the factors flip, so the RIGHT side is slowed instead. Each wheel is clamped to full scale. Because it works on the speeds
// as they actually run (after the ramp), the correction keeps steering while the rover slows down after a release.
inline WheelSpeeds applyHold(WheelSpeeds w, float c) {
  if (!isfinite(c) || c == 0.0f) return w;
  c = clampf(c, -HoldParams::ABS_MAX_C, HoldParams::ABS_MAX_C);
  const float sum = w.fl + w.fr + w.rl + w.rr;
  if (sum == 0.0f) return w;
  const float d = (sum > 0.0f ? 1.0f : -1.0f) * c * 0.5f;
  const float kl = 1.0f - d, kr = 1.0f + d;
  w.fl = clampf(w.fl * kl, -1.0f, 1.0f); w.rl = clampf(w.rl * kl, -1.0f, 1.0f);
  w.fr = clampf(w.fr * kr, -1.0f, 1.0f); w.rr = clampf(w.rr * kr, -1.0f, 1.0f);
  return w;
}

// True when manual driving at this command is a straight move (forward or back), the one the heading hold may correct.
inline bool manualIsStraight(float throttle, float turn) {
  return isfinite(throttle) && isfinite(turn) && fabsf(throttle) >= 0.3f && fabsf(turn) < 0.3f;
}

// True when manual driving has a real turn component (left/right or a diagonal): the rover is expected to rotate.
inline bool manualIsTurn(float throttle, float turn) {
  return isfinite(throttle) && isfinite(turn) && fmaxf(fabsf(throttle), fabsf(turn)) >= 0.3f && fabsf(turn) >= 0.3f;
}

// Stall guard for turns. A turn that is commanded but does not rotate the rover (the gyro stays under MIN_YAW_DPS for LIMIT_S
// in a row) means the wheels are stalled against the floor: that only heats the motors and the L298N drivers. After that the
// motors are cut until the turn command is released (letting go of the button and pressing it again tries once more).
// Needs the IMU: with no gyro there is no way to tell a stall from a turn, so it never trips.
struct StallGuard {
  static constexpr float LIMIT_S = 1.5f;
  static constexpr float MIN_YAW_DPS = 6.0f;
  // Call every control tick. `turning`: a manual turn is being commanded and motion is allowed. Returns true while tripped.
  bool update(float dt, float yawRateDps, bool imuOk, bool turning) {
    if (!turning) {
      low_ = 0;
      tripped_ = false;
      return false;
    }
    if (tripped_) return true;
    if (!imuOk || !isfinite(yawRateDps) || !isfinite(dt) || dt <= 0.0f) {
      low_ = 0;
      return false;
    }
    if (fabsf(yawRateDps) >= MIN_YAW_DPS) low_ = 0;
    else low_ += dt;
    if (low_ >= LIMIT_S) tripped_ = true;
    return tripped_;
  }
  bool tripped() const { return tripped_; }
 private:
  float low_ = 0;
  bool tripped_ = false;
};

// Reversal pause for one wheel. Returns the target the wheel may actually follow right now:
//  * it is moving one way and asked to go the other: the target is 0 (brake to a stop first);
//  * it is at zero but moved the OTHER way less than pauseS ago: still 0 (let it coast down);
//  * otherwise the requested target. `lastMove`: -1 / 0 / +1 direction the wheel last moved; `sinceZero`: seconds at zero.
inline float reverseGate(float target, float applied, int lastMove, float sinceZero, float pauseS) {
  if (!isfinite(target) || target == 0.0f) return 0.0f;
  const int want = target > 0.0f ? 1 : -1;
  const int moving = applied > 0.0f ? 1 : (applied < 0.0f ? -1 : 0);
  if (moving != 0 && moving != want) return 0.0f;
  if (moving == 0 && lastMove != 0 && lastMove != want && sinceZero < pauseS) return 0.0f;
  return target;
}

// PWM on the IN pins, for L298N modules whose EN jumper is fitted (EN always high; MOTOR_EN_WIRED false in config.h).
// The wheel runs while exactly ONE IN pin carries the duty and the other is LOW; both LOW is a stop. dir: +1 forward,
// -1 reverse, 0 stop.
struct InDuty {
  uint32_t in1 = 0, in2 = 0;
};

inline InDuty inPwmDuties(int8_t dir, uint32_t duty) {
  InDuty d;
  if (dir > 0) d.in1 = duty;
  else if (dir < 0) d.in2 = duty;
  return d;
}

#ifdef ARDUINO
#include <Arduino.h>

// Four independent motor drivers (one L298N module per wheel: IN1/IN2 = direction, EN = PWM speed),
// skid-steer mixing, slew-rate limiting and an immediate stop.
//
// SAFETY: motorsBegin() is the FIRST thing setup() calls. It forces every EN and IN pin LOW
// before anything else (WiFi, flash, sensors) can run. For the short time before setup()
// starts, the pins float: fit 10k pull-down resistors on the 4 EN pins, which gate the drivers
// (docs/PINOUT.md).


void motorsBegin();

// Skid-steer drive: throttle and turn in [-1, 1] (turn > 0 = clockwise/right), scaled by `limit`.
// Takes effect through the slew limiter in motorsUpdate().
// `manualPower` > 0 (manual driving) selects the four-move mode at that wheel speed (see mixSkidSteerManual).
// `holdCorr` (manual power mode only): heading-hold correction from HeadingHold, applied when the move is straight.
void motorsDrive(float throttle, float turn, float limit = 1.0f, float manualPower = 0.0f, float holdCorr = 0.0f);
// Bench override of TURN_INNER_SPEED for manual left/right (clamped to -1..1; NaN ignored). Lost at reboot. For tuning only.
void motorsSetTurnInner(float v);
float motorsTurnInner();
void motorsSetStraightScale(float x);  // straight manual driving power, 0.3..1 of full (bench tuning, lost at reboot)
float motorsStraightScale();
void motorsSetRampDown(float x);  // slow-down ramp = x times the speed-up ramp, 0.2..10 (bench tuning, lost at reboot)
float motorsRampDown();
// Live heading-hold parameters (set by /api/tune, read by the control task each tick). Lost at reboot.
void holdSetParams(const HoldParams& p);
HoldParams holdGetParams();
// Direct per-wheel targets in [-1, 1] (FL, FR, RL, RR). Used by drive and by the bench test.
void motorsSetWheels(const float target[W_COUNT]);
// Immediate stop: targets AND outputs go to zero this instant (no ramp).
void motorsStop();
// Apply targets with slew-rate limiting. Call every control tick with the real elapsed time.
void motorsUpdate(float dt);

bool motorsStopped();
void motorsGetApplied(float out[W_COUNT]);
#endif
