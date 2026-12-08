// Host unit tests: Motors (skid-steer mixer).
#include <math.h>
#include "mini_test.h"
#include "motors.h"

// ------------------------------------------------------------ mixer ----

TEST(mixer_straight_pivot_and_turn) {
  WheelSpeeds s = mixSkidSteer(0.5f, 0.0f);
  CHECK(s.fl == 0.5f && s.fr == 0.5f && s.rl == 0.5f && s.rr == 0.5f);
  WheelSpeeds p = mixSkidSteer(0.0f, 0.6f);  // pivot clockwise: left forward, right backward
  CHECK(p.fl > 0 && p.rl > 0 && p.fr < 0 && p.rr < 0);
  CHECK_NEAR(p.fl, -p.fr, 1e-6);
  WheelSpeeds t = mixSkidSteer(0.5f, 0.2f);  // gentle right turn: left side faster
  CHECK(t.fl > t.fr);
}

TEST(mixer_normalises_instead_of_clipping_one_side) {
  WheelSpeeds s = mixSkidSteer(1.0f, 1.0f);  // would be left=2, right=0
  CHECK(fabsf(s.fl) <= 1.0f && fabsf(s.fr) <= 1.0f);
  CHECK_NEAR(s.fl, 1.0, 1e-6);
  CHECK_NEAR(s.fr, 0.0, 1e-6);
  WheelSpeeds q = mixSkidSteer(0.9f, 0.6f);  // left 1.5, right 0.3 -> scaled together, ratio kept
  CHECK_NEAR(q.fr / q.fl, 0.3 / 1.5, 1e-5);
}

TEST(manual_forward_and_back_run_all_four_wheels_at_full_power) {
  WheelSpeeds f = mixSkidSteerManual(0.9f, 0.0f, 0.8f, 1.0f);  // the max_speed cap is ignored on purpose
  CHECK(f.fl == 1.0f && f.fr == 1.0f && f.rl == 1.0f && f.rr == 1.0f);
  WheelSpeeds b = mixSkidSteerManual(-0.5f, 0.1f, 0.8f, 1.0f);
  CHECK(b.fl == -1.0f && b.fr == -1.0f && b.rl == -1.0f && b.rr == -1.0f);
}

TEST(manual_turn_on_the_spot_drives_the_outside_wheels_and_sets_the_inside_ones) {
  WheelSpeeds r = mixSkidSteerManual(0.0f, 0.9f, 0.8f, 1.0f);  // right turn: left side forward, right side stopped
  CHECK(r.fl == 1.0f && r.rl == 1.0f && r.fr == TURN_INNER_SPEED && r.rr == TURN_INNER_SPEED);
  WheelSpeeds l = mixSkidSteerManual(0.0f, -0.9f, 0.8f, 1.0f);  // left turn: right side forward, left side stopped
  CHECK(l.fr == 1.0f && l.rr == 1.0f && l.fl == TURN_INNER_SPEED && l.rl == TURN_INNER_SPEED);
}

TEST(manual_turn_on_the_spot_is_symmetric_and_within_full_scale) {
  for (int ti = -10; ti <= 10; ti++)
    for (int si = -10; si <= 10; si++) {
      const float t = ti / 10.0f, s = si / 10.0f;
      WheelSpeeds w = mixSkidSteerManual(t, s, 0.8f, 1.0f);
      CHECK(fabsf(w.fl) <= 1.0f && fabsf(w.fr) <= 1.0f && fabsf(w.rl) <= 1.0f && fabsf(w.rr) <= 1.0f);
      CHECK(w.fl == w.rl && w.fr == w.rr);  // the two wheels on one side always get the same command
      if (fabsf(s) >= fabsf(t) && fabsf(s) >= 0.3f) {
        const float outer = s > 0 ? w.fl : w.fr, inner = s > 0 ? w.fr : w.fl;
        CHECK(outer == 1.0f);
        CHECK_NEAR(inner, TURN_INNER_SPEED, 1e-6);
      }
    }
}

TEST(manual_diagonal_is_a_normal_arc_with_both_sides_the_same_way) {
  WheelSpeeds d = mixSkidSteerManual(1.0f, 0.55f, 0.8f, 1.0f);  // D-pad top right
  CHECK_NEAR(d.fl, 1.0, 1e-6);
  CHECK(d.fr >= ARC_INNER_MIN_SPEED - 1e-6f && d.fr < d.fl);  // slower side lifted to the floor, same direction
  WheelSpeeds e = mixSkidSteerManual(1.0f, -0.55f, 0.8f, 1.0f);  // top left
  CHECK_NEAR(e.fr, 1.0, 1e-6);
  CHECK(e.fl >= ARC_INNER_MIN_SPEED - 1e-6f && e.fl < e.fr);
  WheelSpeeds b = mixSkidSteerManual(-1.0f, -0.55f, 0.8f, 1.0f);  // reversing arc: both sides backward
  CHECK(b.fl < 0.0f && b.fr < 0.0f && b.fl >= -1.0f && b.fr >= -1.0f);
  WheelSpeeds n = mixSkidSteerManual(0.2f, -0.25f, 0.8f, 1.0f);  // under the 0.3 dead band
  CHECK(n.fl == 0.0f && n.fr == 0.0f && n.rl == 0.0f && n.rr == 0.0f);
}

TEST(manual_power_never_exceeds_full_scale_or_trusts_garbage) {
  WheelSpeeds h = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 5.0f);
  CHECK(h.fl == 1.0f && h.fr == 1.0f);
  WheelSpeeds z = mixSkidSteerManual(1.0f, 0.0f, 0.0f, 1.0f);  // limit 0 still means stopped
  CHECK(z.fl == 0.0f && z.fr == 0.0f);
  WheelSpeeds n = mixSkidSteerManual(NAN, 0.8f, 1.0f, 1.0f);
  CHECK(n.fl == 0.0f && n.fr == 0.0f);
  WheelSpeeds m = mixSkidSteerManual(0.0f, INFINITY, 1.0f, 1.0f);
  CHECK(m.fl == 0.0f && m.fr == 0.0f);
}

// ------------------------------------------------------------ heading hold ----

TEST(hold_steers_both_sides_when_going_forward_and_veering_clockwise) {
  WheelSpeeds f = mixSkidSteerManual(1.0f, 0.0f, 0.8f, 1.0f, TURN_INNER_SPEED, 0.8f);  // straight at 80 %
  CHECK_NEAR(f.fl, 0.8, 1e-6);
  WheelSpeeds a = applyHold(f, 0.2f);  // clockwise veer: slow the left side, speed up the right side
  CHECK_NEAR(a.fl, 0.72, 1e-6); CHECK_NEAR(a.rl, 0.72, 1e-6);
  CHECK_NEAR(a.fr, 0.88, 1e-6); CHECK_NEAR(a.rr, 0.88, 1e-6);
  WheelSpeeds b = applyHold(f, -0.2f);  // counter-clockwise veer
  CHECK_NEAR(b.fr, 0.72, 1e-6); CHECK_NEAR(b.fl, 0.88, 1e-6);
}

TEST(hold_steers_both_sides_when_going_back_and_veering_clockwise) {
  WheelSpeeds r = mixSkidSteerManual(-1.0f, 0.0f, 0.8f, 1.0f, TURN_INNER_SPEED, 0.8f);
  WheelSpeeds a = applyHold(r, 0.2f);  // the right side is the one to slow when reversing
  CHECK_NEAR(a.fr, -0.72, 1e-6); CHECK_NEAR(a.rr, -0.72, 1e-6);
  CHECK_NEAR(a.fl, -0.88, 1e-6); CHECK_NEAR(a.rl, -0.88, 1e-6);
}

TEST(hold_is_capped_clamped_and_ignores_garbage) {
  WheelSpeeds f = mixSkidSteerManual(1.0f, 0.0f, 0.8f, 1.0f, TURN_INNER_SPEED, 0.8f);
  WheelSpeeds a = applyHold(f, 5.0f);  // capped at ABS_MAX_C
  CHECK_NEAR(a.fl, 0.8f * (1.0f - HoldParams::ABS_MAX_C / 2.0f), 1e-6);
  WheelSpeeds full = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f);  // at full power the faster side cannot go past 1.0
  WheelSpeeds c = applyHold(full, 0.2f);
  CHECK_NEAR(c.fl, 0.9, 1e-6); CHECK(c.fr == 1.0f);
  WheelSpeeds n = applyHold(f, NAN);
  CHECK(n.fl == 0.8f && n.fr == 0.8f);
  WheelSpeeds z = applyHold(WheelSpeeds(), 0.2f);  // stopped stays stopped
  CHECK(z.fl == 0.0f && z.fr == 0.0f);
}

TEST(hold_keeps_steering_while_the_speeds_ramp_down) {
  WheelSpeeds slow = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f, TURN_INNER_SPEED, 0.3f);  // a slowed-down state
  WheelSpeeds a = applyHold(slow, 0.2f);
  CHECK(a.fl < a.fr);  // still a differential, in proportion to the speed
  CHECK_NEAR(a.fr - a.fl, 0.2 * 0.3, 1e-6);
}

TEST(straight_scale_only_changes_straight_driving) {
  WheelSpeeds s = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f, TURN_INNER_SPEED, 0.85f);
  CHECK_NEAR(s.fl, 0.85, 1e-6); CHECK_NEAR(s.rr, 0.85, 1e-6);
  WheelSpeeds b = mixSkidSteerManual(-1.0f, 0.0f, 1.0f, 1.0f, TURN_INNER_SPEED, 0.85f);
  CHECK_NEAR(b.fl, -0.85, 1e-6);
  WheelSpeeds t = mixSkidSteerManual(0.0f, 1.0f, 1.0f, 1.0f, TURN_INNER_SPEED, 0.85f);  // turns stay at full power
  CHECK(t.fl == 1.0f);
  WheelSpeeds lo = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f, TURN_INNER_SPEED, 0.0f);  // clamped to 0.3
  CHECK_NEAR(lo.fl, 0.3, 1e-6);
  WheelSpeeds n = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f, TURN_INNER_SPEED, NAN);
  CHECK(n.fl == 1.0f);
}

TEST(hold_waits_to_settle_then_follows_the_yaw_rate_and_resets) {
  HeadingHold h;
  h.setTrim(0.0f, 0.0f);
  CHECK(h.update(0.01f, 10.0f, true, true) == 0.0f);  // inside the settle time
  float c = 0;
  for (int i = 0; i < 100; i++) c = h.update(0.01f, 5.0f, true, true);  // 1 s of 5 deg/s clockwise
  CHECK(c > 0.0f && c <= HoldParams().maxC);
  CHECK(h.update(0.01f, 5.0f, true, false) == 0.0f);  // a stop or a turn resets it
  CHECK(h.update(0.01f, 5.0f, true, true) == 0.0f);   // and it has to settle again
  HeadingHold g;
  g.setTrim(0.0f, 0.0f);
  for (int i = 0; i < 100; i++) g.update(0.01f, -5.0f, true, true);
  CHECK(g.correction() < 0.0f);
  HeadingHold z;
  z.setTrim(0.0f, 0.0f);
  for (int i = 0; i < 100; i++) z.update(0.01f, 5.0f, false, true);  // IMU not answering: no correction
  CHECK(z.correction() == 0.0f);
}

TEST(manual_is_straight_only_for_a_deliberate_forward_or_back) {
  CHECK(manualIsStraight(1.0f, 0.0f) && manualIsStraight(-0.5f, 0.2f));
  CHECK(!manualIsStraight(0.2f, 0.0f) && !manualIsStraight(1.0f, 0.55f) && !manualIsStraight(0.0f, 1.0f));
}

TEST(manual_turn_inner_speed_can_be_overridden_and_garbage_stops_the_rover) {
  WheelSpeeds a = mixSkidSteerManual(0.0f, 1.0f, 1.0f, 1.0f, 0.2f);  // right turn, inside wheels at 20%
  CHECK(a.fl == 1.0f && a.rl == 1.0f);
  CHECK_NEAR(a.fr, 0.2, 1e-6); CHECK_NEAR(a.rr, 0.2, 1e-6);
  WheelSpeeds b = mixSkidSteerManual(0.0f, -1.0f, 1.0f, 1.0f, -0.5f);  // left turn, inside wheels reversing
  CHECK(b.fr == 1.0f && b.rr == 1.0f);
  CHECK_NEAR(b.fl, -0.5, 1e-6);
  WheelSpeeds c = mixSkidSteerManual(0.0f, 1.0f, 1.0f, 1.0f, 9.0f);  // out of range is clamped
  CHECK(c.fr == 1.0f && c.fl == 1.0f);
  WheelSpeeds n = mixSkidSteerManual(0.0f, 1.0f, 1.0f, 1.0f, NAN);
  CHECK(n.fl == 0.0f && n.fr == 0.0f && n.rl == 0.0f && n.rr == 0.0f);
  WheelSpeeds s = mixSkidSteerManual(1.0f, 0.0f, 1.0f, 1.0f, 0.2f);  // straight driving ignores it
  CHECK(s.fl == 1.0f && s.fr == 1.0f);
}

TEST(hold_params_are_clamped_and_garbage_falls_back_to_defaults) {
  HoldParams w;
  w.kp = 5.0f; w.ki = -1.0f; w.kii = NAN; w.maxC = 9.0f; w.settleS = INFINITY;
  HoldParams s = w.sanitized();
  CHECK(s.kp == 0.2f && s.ki == 0.0f && s.kii == HoldParams().kii);
  CHECK(s.maxC == HoldParams::ABS_MAX_C && s.settleS == HoldParams().settleS);
}

TEST(hold_can_be_switched_off) {
  HeadingHold h;
  HoldParams p; p.enabled = false;
  h.setParams(p);
  for (int i = 0; i < 300; i++) CHECK(h.update(0.01f, 20.0f, true, true) == 0.0f);
}

// A simple plant: the rover veers clockwise at `bias` deg/s with no correction, and a correction c removes gain*c deg/s.
// The yaw rate follows that with a 0.2 s lag (the rover's inertia).
static float runHold(HeadingHold& h, float bias, float gain, float seconds, float* finalErr, float* finalRate, int dir = 1) {
  float c = 0, rate = 0;
  for (int i = 0; i < (int)(seconds * 100); i++) {
    rate += ((bias - gain * c) - rate) * 0.01f / 0.2f;
    c = h.update(0.01f, rate, true, true, dir);
  }
  if (finalErr) *finalErr = h.errorDeg();
  if (finalRate) *finalRate = rate;
  return c;
}

TEST(hold_settles_straight_for_a_steadily_leaning_rover) {
  for (float gain : {20.0f, 60.0f, 200.0f}) {
    HeadingHold h;
    float err = 99, rate = 99;
    float c = runHold(h, 6.0f, gain, 40.0f, &err, &rate);  // leans 6 deg/s clockwise
    CHECK(fabsf(rate) < 0.3f);       // no more veer
    CHECK(c > 0.0f && c <= HoldParams().maxC);
    CHECK(fabsf(h.errorDeg()) < 3.0f);  // and it came back to within a few degrees of the starting heading
  }
}

TEST(hold_remembers_the_lean_per_direction_and_starts_the_next_run_compensated) {
  HeadingHold h;
  h.setTrim(0.0f, 0.0f);
  HoldParams on; on.ff = true;  // the memory is off by default
  h.setParams(on);
  const float c1 = runHold(h, 6.0f, 60.0f, 8.0f, nullptr, nullptr, +1);
  h.update(0.01f, 0.0f, true, false);  // run ends (button released): the correction is remembered
  CHECK(fabsf(h.remembered(+1) - c1) < 0.05f);
  CHECK(h.remembered(-1) == 0.0f);   // reversing is its own memory
  // a new run: the remembered correction fades in over the first second, then carries fully
  h.breakAnchor();  // (the carried heading error would add its own correction)
  float first = 0;
  for (int i = 0; i < 110; i++) first = h.update(0.01f, 0.0f, true, true, +1);
  CHECK(fabsf(first - h.remembered(+1)) < 1e-4f);
  // with the memory switched off the first tick is zero
  HeadingHold g;
  g.setTrim(0.0f, 0.0f);
  HoldParams p; p.ff = false;
  g.setParams(p);
  runHold(g, 6.0f, 60.0f, 8.0f, nullptr, nullptr);
  g.update(0.01f, 0.0f, true, false);
  CHECK(g.update(0.01f, 0.0f, true, true) == 0.0f);
}

TEST(hold_does_not_remember_short_runs) {
  HeadingHold h;
  h.setTrim(0.0f, 0.0f);
  HoldParams on; on.ff = true;
  h.setParams(on);
  runHold(h, 6.0f, 60.0f, 1.0f, nullptr, nullptr);
  h.update(0.01f, 0.0f, true, false);
  CHECK(h.remembered(+1) == 0.0f);
}

TEST(hold_rides_out_a_short_gyro_dropout_by_holding_the_last_correction) {
  HeadingHold h;
  float c = 0;
  for (int i = 0; i < 100; i++) c = h.update(0.01f, 5.0f, true, true);  // 1 s healthy, correction built up
  CHECK(c > 0.0f && h.mode() == HOLD_GYRO);
  float d = 0;
  for (int i = 0; i < 20; i++) d = h.update(0.01f, 0.0f, false, true);  // 0.2 s dropout (< IMU_GRACE_S)
  CHECK(d == c && h.mode() == HOLD_GYRO);
  float e = h.update(0.01f, 5.0f, true, true);  // back: closed loop continues, no jump
  CHECK(fabsf(e - c) < 0.05f);
}

TEST(hold_falls_back_to_the_learned_trim_when_the_gyro_is_lost) {
  HeadingHold h;
  const float lean = runHold(h, 6.0f, 60.0f, 8.0f, nullptr, nullptr, +1);  // a clean run teaches the forward trim
  h.update(0.01f, 0.0f, true, false);
  const float trim = h.remembered(+1);
  CHECK(fabsf(trim - lean) < 0.05f && trim > 0.0f);
  float c = 0;
  for (int i = 0; i < 100; i++) c = h.update(0.01f, 0.0f, false, true, +1);  // the gyro is dead for the whole run
  CHECK(h.mode() == HOLD_TRIM);
  CHECK_NEAR(c, trim, 1e-6);
  // not learned from a run with a dropout: the trim stays what the clean run taught
  h.update(0.01f, 0.0f, true, false);
  CHECK_NEAR(h.remembered(+1), trim, 1e-6);
  CHECK(h.mode() == HOLD_OFF);
}

TEST(hold_with_no_trim_and_no_gyro_applies_nothing_and_a_nan_rate_counts_as_lost) {
  HeadingHold h;
  h.setTrim(0.0f, 0.0f);
  float c = 1;
  for (int i = 0; i < 100; i++) c = h.update(0.01f, NAN, true, true);
  CHECK(c == 0.0f && h.mode() == HOLD_TRIM);
  CHECK(isfinite(c));
}

TEST(hold_restarts_its_angle_when_the_gyro_comes_back) {
  HeadingHold h;
  for (int i = 0; i < 100; i++) h.update(0.01f, 8.0f, true, true);  // builds a 8 degree error
  CHECK(h.errorDeg() > 5.0f);
  for (int i = 0; i < 60; i++) h.update(0.01f, 0.0f, false, true);  // 0.6 s lost: into TRIM
  CHECK(h.mode() == HOLD_TRIM && h.errorDeg() == 0.0f);
  h.update(0.01f, 0.0f, true, true);
  CHECK(h.mode() == HOLD_GYRO && fabsf(h.errorDeg()) < 0.1f);
}

TEST(hold_later_runs_blend_into_the_trim_instead_of_replacing_it) {
  HeadingHold h;
  runHold(h, 6.0f, 60.0f, 8.0f, nullptr, nullptr, +1);
  h.update(0.01f, 0.0f, true, false);
  const float first = h.remembered(+1);
  runHold(h, 0.0f, 60.0f, 8.0f, nullptr, nullptr, +1);  // a run with no lean at all
  h.update(0.01f, 0.0f, true, false);
  const float second = h.remembered(+1);
  CHECK(second < first && second > 0.0f);  // moved toward zero, but not all the way
}

TEST(hold_remembers_the_starting_heading_across_stops_until_a_turn_or_a_long_idle) {
  HeadingHold h;
  for (int i = 0; i < 100; i++) h.update(0.01f, 4.0f, true, true);   // run 1 ends 4 degrees clockwise of the anchor
  const float e1 = h.errorDeg();
  CHECK(e1 > 2.0f);
  for (int i = 0; i < 100; i++) h.update(0.01f, 0.0f, true, false);  // stopped for 1 s
  CHECK_NEAR(h.errorDeg(), e1, 1e-6);                                  // the error is still remembered
  float c = 0;
  for (int i = 0; i < 40; i++) c = h.update(0.01f, 0.0f, true, true);   // run 2 starts by steering back (c > 0 = counter it)
  CHECK(c > 0.0f);
  h.breakAnchor();                                                      // a deliberate turn
  CHECK(h.errorDeg() == 0.0f);
  HeadingHold g;
  for (int i = 0; i < 100; i++) g.update(0.01f, 4.0f, true, true);
  for (int i = 0; i < 6100; i++) g.update(0.01f, 0.0f, true, false);   // 61 s idle
  CHECK(g.errorDeg() == 0.0f);
}

TEST(a_fresh_hold_starts_a_run_already_compensated_with_the_seeded_trim) {
  HeadingHold f, b;
  float cf = 0, cb = 0;
  const float first = f.update(0.01f, 0.0f, true, true, +1);
  CHECK(first > 0.0f && first < 0.1f * HOLD_TRIM_FWD_SEED);  // fading in: tiny at the very start
  for (int i = 0; i < 120; i++) { cf = f.update(0.01f, 0.0f, true, true, +1); cb = b.update(0.01f, 0.0f, true, true, -1); }
  CHECK_NEAR(cf, HOLD_TRIM_FWD_SEED, 1e-4);   // full trim after the fade
  CHECK_NEAR(cb, HOLD_TRIM_BACK_SEED, 1e-4);
  CHECK(HoldParams().ff && HoldParams().kp > 0.05f && HoldParams().maxC >= 0.8f);
}

TEST(reversal_brakes_first_then_pauses_then_goes) {
  const float P = 0.15f;
  CHECK(reverseGate(-1.0f, 1.0f, 1, 0.0f, P) == 0.0f);   // moving forward, told to reverse: brake to zero first
  CHECK(reverseGate(-1.0f, 0.0f, 1, 0.05f, P) == 0.0f);  // just stopped: wait for it to coast down
  CHECK(reverseGate(-1.0f, 0.0f, 1, 0.20f, P) == -1.0f); // pause over: reverse is allowed
  CHECK(reverseGate(-1.0f, 0.0f, 0, 0.0f, P) == -1.0f);  // it never moved: no pause
  CHECK(reverseGate(1.0f, 0.0f, 1, 0.0f, P) == 1.0f);    // same direction again: no pause
  CHECK(reverseGate(1.0f, 0.5f, 1, 0.0f, P) == 1.0f);    // speeding up the way it is going
  CHECK(reverseGate(0.0f, 1.0f, 1, 0.0f, P) == 0.0f);    // a stop stays a stop
  CHECK(reverseGate(NAN, 1.0f, 1, 0.0f, P) == 0.0f);     // garbage stops
}

// ------------------------------------------------------------ stall guard ----

TEST(manual_is_turn_only_when_a_real_turn_is_commanded) {
  CHECK(manualIsTurn(0.0f, 1.0f) && manualIsTurn(0.0f, -0.5f) && manualIsTurn(1.0f, 0.55f));
  CHECK(!manualIsTurn(1.0f, 0.0f) && !manualIsTurn(1.0f, 0.2f) && !manualIsTurn(0.1f, 0.2f) && !manualIsTurn(NAN, 1.0f));
}

TEST(turns_never_reverse_the_inside_wheels_the_motors_cannot_spin_the_rover) {
  CHECK(TURN_INNER_SPEED >= 0.0f && TURN_INNER_SPEED < 1.0f);
}

TEST(stall_guard_trips_after_the_limit_without_rotation_and_resets_on_release) {
  StallGuard g;
  bool t = false;
  for (int i = 0; i < 140; i++) t = g.update(0.01f, 1.0f, true, true);  // 1.4 s of nothing: not yet
  CHECK(!t);
  for (int i = 0; i < 20; i++) t = g.update(0.01f, 1.0f, true, true);
  CHECK(t && g.tripped());
  CHECK(g.update(0.01f, 90.0f, true, true));   // stays cut even if something moves it, until the button is released
  CHECK(!g.update(0.01f, 0.0f, true, false));  // released
  CHECK(!g.update(0.01f, 0.0f, true, true));   // and a new press gets a fresh 1.5 s
}

TEST(stall_guard_never_trips_while_the_rover_is_rotating_or_without_a_gyro) {
  StallGuard g;
  for (int i = 0; i < 1000; i++) CHECK(!g.update(0.01f, 20.0f, true, true));  // 10 s of real turning
  StallGuard h;
  for (int i = 0; i < 1000; i++) CHECK(!h.update(0.01f, 0.0f, false, true));  // IMU not answering: cannot tell
  StallGuard k;
  for (int i = 0; i < 1000; i++) CHECK(!k.update(0.01f, NAN, true, true));
  StallGuard m;  // a short bump of rotation resets the count
  for (int i = 0; i < 100; i++) m.update(0.01f, 0.0f, true, true);
  m.update(0.01f, 15.0f, true, true);
  bool t = false;
  for (int i = 0; i < 100; i++) t = m.update(0.01f, 0.0f, true, true);
  CHECK(!t);
}

// ----------------------------------------------- PWM on the IN pins (EN jumpered high) ----

TEST(in_pwm_puts_the_duty_on_exactly_one_pin) {
  InDuty f = inPwmDuties(+1, 700);
  CHECK(f.in1 == 700 && f.in2 == 0);
  InDuty r = inPwmDuties(-1, 700);
  CHECK(r.in1 == 0 && r.in2 == 700);
}

TEST(in_pwm_stop_leaves_both_pins_low) {
  InDuty s = inPwmDuties(0, 1023);  // even a stray duty must not move a wheel that is told to stop
  CHECK(s.in1 == 0 && s.in2 == 0);
  InDuty z = inPwmDuties(+1, 0);
  CHECK(z.in1 == 0 && z.in2 == 0);
}

TEST(in_pwm_never_drives_both_pins_for_any_direction_or_duty) {
  for (int d = -2; d <= 2; d++)
    for (uint32_t duty = 0; duty <= 1023; duty += 31) {
      InDuty x = inPwmDuties((int8_t)d, duty);
      CHECK(x.in1 == 0 || x.in2 == 0);  // both high would be the L298N's "brake" with the wheel fighting itself
    }
}

TEST(as_built_pin_map_is_consistent) {
  // GPS data is on GPIO 16, and the unwired EN pins (one of which is also 16) are never driven in this mode.
  CHECK(PIN_GPS_RX == 16);
  CHECK(!MOTOR_EN_WIRED);
  for (int w = 0; w < W_COUNT; w++) CHECK(PIN_MOTOR_IN1[w] != PIN_GPS_RX && PIN_MOTOR_IN2[w] != PIN_GPS_RX);
}

TEST(mixer_clamps_wild_inputs_and_applies_the_limit) {
  WheelSpeeds s = mixSkidSteer(50.0f, -50.0f, 0.5f);
  CHECK(fabsf(s.fl) <= 0.5f + 1e-6f && fabsf(s.fr) <= 0.5f + 1e-6f);
  WheelSpeeds z = mixSkidSteer(NAN, NAN);  // garbage in -> stopped out
  CHECK(z.fl == 0.0f && z.fr == 0.0f && z.rl == 0.0f && z.rr == 0.0f);
  WheelSpeeds i = mixSkidSteer(INFINITY, 0.0f);
  CHECK(i.fl == 0.0f && i.fr == 0.0f);
}
