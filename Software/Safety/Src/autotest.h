#pragma once
// Stand-alone straight-line test: forward / back cycles with growing legs, no network, no operator.
//
// Plain C++ (unit-tested on a laptop). The control task feeds it once per tick and obeys the answer; the rover's normal safety
// layer, heading PID and motor code do the actual driving, so the test exercises exactly what the operator drives with.
//
// Sequence (all times in config.h): wait until the gyro is calibrated and the rover is level -> countdown (walk away) ->
//   forward leg, pause, back leg, pause (= one cycle) ... each cycle's legs are LEG_STEP longer than the last, up to LEG_MAX.
// The test ends after the last cycle that fits in the total time, so the rover finishes where it started.
//
// Fail-safe by design: it never starts unless everything is healthy, and ANY surprise (gyro lost, rover disarmed by anyone or
// anything, heading error too large, tilt) ends it for good until the next power-on. It never retries.
#include <math.h>
#include <stdint.h>
#include "config.h"

enum class AtState : uint8_t { OFF = 0, WAIT_READY, COUNTDOWN, FWD, PAUSE_FWD, BACK, PAUSE_BACK, DONE, ABORTED };

struct AtIn {
  bool ready = false;        // gyro calibrated and answering, rover level
  bool imuOk = false;        // gyro answering right now
  bool armed = false;        // the rover is in MANUAL mode
  float headingErrDeg = 0;   // angle from the heading the test started on (the heading PID's anchor error)
  bool wheelsOn = true;      // the motor outputs are actually non-zero (false while commanded = nothing is driving the wheels)
};

struct AtOut {
  bool wantArm = false;      // arm the rover (it is disarmed) -- repeated each tick until it is armed
  bool drive = false;        // send the drive command `throttle` this tick (0 = stand still but keep the command fresh)
  float throttle = 0;        // +1 forward, -1 back, 0 stand still
  bool disarm = false;       // the test is over: make sure the rover is disarmed
};

class AutoTest {
 public:
  void enable() { reset(); state_ = AtState::WAIT_READY; }
  bool enabled() const { return state_ != AtState::OFF; }
  // True from the countdown until the test finishes: the rover is (about to be) driven by the test and the page must keep out.
  bool busy() const { return state_ != AtState::OFF && state_ != AtState::DONE && state_ != AtState::ABORTED; }
  bool running() const { return state_ == AtState::FWD || state_ == AtState::PAUSE_FWD || state_ == AtState::BACK || state_ == AtState::PAUSE_BACK; }
  AtState state() const { return state_; }
  const char* reason() const { return reason_; }
  uint16_t cycle() const { return cycle_; }          // 1-based cycle in progress (0 before the first)
  float legSeconds() const { return legS_; }
  float elapsedS() const { return totalS_; }        // since the first forward leg began
  float countdownLeftS() const { return state_ == AtState::COUNTDOWN ? fmaxf(0.0f, AUTOTEST_COUNTDOWN_S - t_) : 0.0f; }

  // End the test now (any reason). The first reason sticks.
  void abort(const char* why) {
    if (state_ == AtState::OFF || state_ == AtState::DONE || state_ == AtState::ABORTED) return;
    state_ = AtState::ABORTED;
    reason_ = why;
    needDisarm_ = true;
  }
  void armRefused(const char* why) { abort(why && *why ? why : "arm refused"); }

  // A leg that just finished (read once): which way, how long it drove, and its index (1-based, forward and back count separately).
  bool takeLegEnd(int* dir, float* secs, uint16_t* index) {
    if (!legEnded_) return false;
    legEnded_ = false;
    *dir = endedDir_;
    *secs = endedSecs_;
    *index = endedIndex_;
    return true;
  }
  bool legJustStarted(int* dir) {  // read once
    if (!legStarted_) return false;
    legStarted_ = false;
    *dir = startedDir_;
    return true;
  }

  AtOut step(float dt, const AtIn& in) {
    AtOut o;
    if (!(dt > 0.0f) || !isfinite(dt)) dt = 0.01f;
    if (dt > 0.2f) dt = 0.2f;
    switch (state_) {
      case AtState::OFF:
        return o;
      case AtState::DONE:
      case AtState::ABORTED:
        // Disarm ONCE when the test ends, then leave the rover alone: the page can arm and drive it again.
        o.disarm = needDisarm_ && in.armed;
        needDisarm_ = false;
        return o;
      case AtState::WAIT_READY:
        waitS_ += dt;
        stableS_ = in.ready ? stableS_ + dt : 0.0f;
        if (waitS_ > AUTOTEST_READY_TIMEOUT_S) { abort("gyro not ready"); break; }
        if (stableS_ >= 2.0f) { state_ = AtState::COUNTDOWN; t_ = 0; }
        return o;
      case AtState::COUNTDOWN:
        if (!in.ready) { state_ = AtState::WAIT_READY; stableS_ = 0; return o; }  // moved, tilted or the gyro hiccuped: start over
        t_ += dt;
        if (t_ >= AUTOTEST_COUNTDOWN_S) beginLeg(AtState::FWD);
        return o;
      default:
        break;
    }
    if (state_ == AtState::ABORTED) { o.disarm = true; needDisarm_ = false; return o; }

    // ---- running (FWD / PAUSE_FWD / BACK / PAUSE_BACK) ----
    if (!in.imuOk) { abort("gyro lost"); o.disarm = true; needDisarm_ = false; return o; }
    if (!in.armed) {
      armWaitS_ += dt;
      if (armWaitS_ > 1.5f) {  // nobody disarmed it before it ever armed: the arm was refused. After that, a disarm is an abort.
        abort(everArmed_ ? "stopped (disarmed)" : "arm refused");
        o.disarm = true; needDisarm_ = false;
        return o;
      }
      o.wantArm = true;
      return o;  // hold still until it is armed
    }
    everArmed_ = true;
    armWaitS_ = 0;
    if (fabsf(in.headingErrDeg) > AUTOTEST_MAX_HEADING_ERR_DEG) { abort("heading error too large"); o.disarm = true; needDisarm_ = false; return o; }

    t_ += dt;
    totalS_ += dt;
    o.drive = true;
    // Driving legs must move the wheels. If the outputs stay at zero (a safety stop, a wiring or power fault) the test is
    // pointless and the rover is not doing what it was told: end it with a clear reason instead of idling through the schedule.
    if ((state_ == AtState::FWD || state_ == AtState::BACK) && !in.wheelsOn) {
      noDriveS_ += dt;
      if (noDriveS_ > 2.0f) { abort("no motor output"); o.disarm = true; needDisarm_ = false; return o; }
    } else {
      noDriveS_ = 0;
    }
    switch (state_) {
      case AtState::FWD:
        o.throttle = +1.0f;
        if (t_ >= legS_) endLeg(+1, AtState::PAUSE_FWD);
        break;
      case AtState::PAUSE_FWD:
        o.throttle = 0.0f;
        if (t_ >= AUTOTEST_PAUSE_S) beginLeg(AtState::BACK);
        break;
      case AtState::BACK:
        o.throttle = -1.0f;
        if (t_ >= legS_) endLeg(-1, AtState::PAUSE_BACK);
        break;
      case AtState::PAUSE_BACK:
        o.throttle = 0.0f;
        if (t_ >= AUTOTEST_PAUSE_S) {
          // one cycle done: lengthen the legs, and stop if another cycle would not fit in the total time
          legS_ = fminf(AUTOTEST_LEG_MAX_S, legS_ + AUTOTEST_LEG_STEP_S);
          const float nextCycle = 2.0f * legS_ + 2.0f * AUTOTEST_PAUSE_S;
          if (totalS_ + nextCycle > AUTOTEST_TOTAL_S) { state_ = AtState::DONE; reason_ = "finished"; needDisarm_ = true; o.throttle = 0; }
          else beginLeg(AtState::FWD);
        }
        break;
      default:
        break;
    }
    if (totalS_ > AUTOTEST_TOTAL_S + 15.0f && state_ != AtState::DONE) { state_ = AtState::DONE; reason_ = "time limit"; needDisarm_ = true; o.throttle = 0; }
    return o;
  }

 private:
  void reset() { *this = AutoTest(); }
  void beginLeg(AtState s) {
    if (s == AtState::FWD) { cycle_++; if (cycle_ == 1) legS_ = AUTOTEST_LEG_START_S; }
    state_ = s;
    t_ = 0;
    legStarted_ = true;
    startedDir_ = s == AtState::FWD ? +1 : -1;
  }
  void endLeg(int dir, AtState next) {
    legEnded_ = true;
    endedDir_ = dir;
    endedSecs_ = t_;
    endedIndex_ = cycle_;
    state_ = next;
    t_ = 0;
  }

  AtState state_ = AtState::OFF;
  const char* reason_ = "";
  float t_ = 0, waitS_ = 0, stableS_ = 0, totalS_ = 0, armWaitS_ = 0, noDriveS_ = 0;
  float legS_ = AUTOTEST_LEG_START_S;
  uint16_t cycle_ = 0;
  bool everArmed_ = false, needDisarm_ = false;
  bool legEnded_ = false, legStarted_ = false;
  int endedDir_ = 0, startedDir_ = 0;
  float endedSecs_ = 0;
  uint16_t endedIndex_ = 0;
};
