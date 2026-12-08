#include "autotest.h"
#include <string>
#include <vector>
#include "mini_test.h"

// Drives the state machine with a healthy rover for `secs` seconds; returns the last output.
static AtIn healthy() {
  AtIn i;
  i.ready = true; i.imuOk = true; i.armed = false; i.headingErrDeg = 0;
  return i;
}

// A minimal rover: arms when asked, otherwise just reports what the test wants. Returns the seconds the throttle was +1 / -1 / 0.
struct Sim {
  AutoTest t;
  AtIn in = healthy();
  float fwd = 0, back = 0, still = 0, time = 0;
  AtOut last;
  bool disarmed = false;
  void run(float secs, bool autoArm = true) {
    for (float x = 0; x < secs; x += 0.01f) {
      last = t.step(0.01f, in);
      time += 0.01f;
      if (last.wantArm && autoArm) in.armed = true;
      if (last.disarm) { in.armed = false; disarmed = true; }
      if (last.drive) { if (last.throttle > 0) fwd += 0.01f; else if (last.throttle < 0) back += 0.01f; else still += 0.01f; }
    }
  }
};

TEST(autotest_is_inert_until_enabled) {
  Sim s;
  s.run(100);
  CHECK(!s.t.enabled() && !s.last.drive && !s.last.wantArm && s.fwd == 0.0f);
}

TEST(autotest_waits_for_a_ready_gyro_then_counts_down_without_moving) {
  Sim s;
  s.t.enable();
  s.in.ready = false;
  s.run(10);
  CHECK(s.t.state() == AtState::WAIT_READY && !s.last.wantArm);
  s.in.ready = true;
  s.run(3);
  CHECK(s.t.state() == AtState::COUNTDOWN);
  s.run(AUTOTEST_COUNTDOWN_S - 5);
  CHECK(s.t.state() == AtState::COUNTDOWN && !s.last.drive && s.fwd == 0.0f);
  s.run(8);
  CHECK(s.t.running());
}

TEST(autotest_countdown_restarts_if_the_rover_is_disturbed) {
  Sim s;
  s.t.enable();
  s.run(2.5f + 20.0f);
  CHECK(s.t.state() == AtState::COUNTDOWN);
  s.in.ready = false;  // picked up / tilted / gyro hiccup
  s.run(0.1f);
  CHECK(s.t.state() == AtState::WAIT_READY);
  s.in.ready = true;
  s.run(2.5f + AUTOTEST_COUNTDOWN_S - 5.0f);
  CHECK(s.t.state() == AtState::COUNTDOWN && s.fwd == 0.0f);  // the full countdown again
}

TEST(autotest_gives_up_if_the_gyro_never_becomes_ready_and_never_moves) {
  Sim s;
  s.t.enable();
  s.in.ready = false;
  s.run(AUTOTEST_READY_TIMEOUT_S + 5);
  CHECK(s.t.state() == AtState::ABORTED && s.fwd == 0.0f && s.back == 0.0f);
}

TEST(autotest_runs_incremental_cycles_with_pauses_and_ends_inside_the_total_time) {
  Sim s;
  s.t.enable();
  s.run(2.5f + AUTOTEST_COUNTDOWN_S + 1.0f);
  s.run(AUTOTEST_TOTAL_S + 60.0f);
  CHECK(s.t.state() == AtState::DONE);
  CHECK(s.t.elapsedS() <= AUTOTEST_TOTAL_S + 0.5f && s.t.elapsedS() > AUTOTEST_TOTAL_S - 2.0f * (2.0f * AUTOTEST_LEG_MAX_S + 2.0f * AUTOTEST_PAUSE_S));
  CHECK_NEAR(s.fwd, s.back, 0.1f);  // every forward leg has its back leg: it ends where it started
  CHECK(s.disarmed && !s.in.armed);
  CHECK(s.t.cycle() > 10);
}

TEST(autotest_legs_grow_by_the_step_up_to_the_maximum_with_the_pause_between) {
  Sim s;
  s.t.enable();
  s.run(2.5f + AUTOTEST_COUNTDOWN_S + 0.5f);
  std::vector<float> legs;
  float pauseMin = 1e9f;
  float pauseRun = 0;
  for (int i = 0; i < 60000 && legs.size() < 24; i++) {
    s.run(0.01f);
    int d; float secs; uint16_t idx;
    if (s.t.takeLegEnd(&d, &secs, &idx)) legs.push_back(secs);
    // measure the standing-still stretches
    if (s.last.drive && s.last.throttle == 0.0f) pauseRun += 0.01f;
    else if (pauseRun > 0) { pauseMin = fminf(pauseMin, pauseRun); pauseRun = 0; }
  }
  CHECK(legs.size() >= 20);
  CHECK_NEAR(legs[0], AUTOTEST_LEG_START_S, 0.05f);
  CHECK_NEAR(legs[1], AUTOTEST_LEG_START_S, 0.05f);          // forward and back of cycle 1 are equal
  CHECK_NEAR(legs[2], AUTOTEST_LEG_START_S + AUTOTEST_LEG_STEP_S, 0.05f);  // cycle 2 is longer
  CHECK_NEAR(legs[3], AUTOTEST_LEG_START_S + AUTOTEST_LEG_STEP_S, 0.05f);
  for (float l : legs) CHECK(l <= AUTOTEST_LEG_MAX_S + 0.05f);
  CHECK_NEAR(legs[legs.size() - 1], AUTOTEST_LEG_MAX_S, 0.05f);  // reached the cap
  CHECK(pauseMin >= AUTOTEST_PAUSE_S - 0.05f);                     // at least 5 s standing still between every two legs
}

TEST(autotest_aborts_for_good_if_the_gyro_is_lost_while_driving) {
  Sim s;
  s.t.enable();
  s.run(2.5f + AUTOTEST_COUNTDOWN_S + 3.0f);
  CHECK(s.t.running());
  s.in.imuOk = false;
  s.run(0.05f);
  CHECK(s.t.state() == AtState::ABORTED && s.disarmed);
  s.in.imuOk = true; s.in.ready = true;
  const float f = s.fwd;
  s.run(60);                                   // it never retries
  CHECK(s.t.state() == AtState::ABORTED && s.fwd == f && !s.in.armed);
}

TEST(autotest_aborts_if_anyone_disarms_the_rover_and_does_not_rearm) {
  Sim s;
  s.t.enable();
  s.run(2.5f + AUTOTEST_COUNTDOWN_S + 3.0f);
  CHECK(s.in.armed && s.t.running());
  s.in.armed = false;  // the page's STOP, or a safety disarm (tilt, link ...)
  s.run(3.0f, false);
  CHECK(s.t.state() == AtState::ABORTED);
  s.run(30.0f);
  CHECK(!s.in.armed && s.t.state() == AtState::ABORTED);
}

TEST(autotest_aborts_if_the_arm_is_refused_and_if_the_heading_runs_away) {
  Sim s;
  s.t.enable();
  s.run(2.5f + AUTOTEST_COUNTDOWN_S + 0.5f, false);  // nothing ever arms
  s.run(3.0f, false);
  CHECK(s.t.state() == AtState::ABORTED && s.fwd == 0.0f);
  Sim h;
  h.t.enable();
  h.run(2.5f + AUTOTEST_COUNTDOWN_S + 3.0f);
  h.in.headingErrDeg = AUTOTEST_MAX_HEADING_ERR_DEG + 1.0f;
  h.run(0.1f);
  CHECK(h.t.state() == AtState::ABORTED && h.disarmed);
}

TEST(autotest_busy_covers_the_whole_test_and_abort_is_sticky) {
  Sim s;
  CHECK(!s.t.busy());
  s.t.enable();
  CHECK(s.t.busy());
  s.t.abort("user");
  CHECK(!s.t.busy() && s.t.state() == AtState::ABORTED);
  s.t.abort("second");
  CHECK(std::string(s.t.reason()) == "user");  // the first reason sticks
}

TEST(autotest_aborts_when_the_wheels_never_get_power) {
  AutoTest t;
  t.enable();
  AtIn in;
  in.ready = true; in.imuOk = true; in.armed = false; in.wheelsOn = false;
  for (int i = 0; i < 4000 && t.state() != AtState::FWD; i++) { in.armed = t.running(); t.step(0.01f, in); }
  CHECK(t.state() == AtState::FWD);
  bool disarmed = false;
  for (int i = 0; i < 400 && t.state() == AtState::FWD; i++) { in.armed = true; if (t.step(0.01f, in).disarm) disarmed = true; }
  CHECK(t.state() == AtState::ABORTED);
  CHECK(std::string(t.reason()) == "no motor output");
  CHECK(disarmed || t.step(0.01f, in).disarm);
}

TEST(autotest_leaves_the_rover_alone_after_it_ended) {
  AutoTest t;
  t.enable();
  t.abort("test");
  AtIn in;
  in.armed = true;
  CHECK(t.step(0.01f, in).disarm);   // the end-of-test disarm, once
  CHECK(!t.step(0.01f, in).disarm);  // then a person can arm and drive it again
  in.armed = true;
  for (int i = 0; i < 100; i++) CHECK(!t.step(0.01f, in).disarm);
}
