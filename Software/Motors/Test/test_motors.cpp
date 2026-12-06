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

TEST(pivot_floor_lifts_a_weak_spin_on_the_spot) {
  WheelSpeeds p = mixSkidSteerManual(0.0f, 0.6f, 0.8f, 0.75f);  // 0.6*0.8 = 0.48 would only hum
  CHECK_NEAR(p.fl, 0.75, 1e-6);
  CHECK_NEAR(p.rl, 0.75, 1e-6);
  CHECK_NEAR(p.fr, -0.75, 1e-6);
  CHECK_NEAR(p.rr, -0.75, 1e-6);
  WheelSpeeds q = mixSkidSteerManual(0.0f, -0.4f, 0.8f, 0.75f);  // anticlockwise: left side backward
  CHECK(q.fl < 0 && q.rl < 0 && q.fr > 0 && q.rr > 0);
  CHECK_NEAR(q.fl, -0.75, 1e-6);
}

TEST(pivot_floor_leaves_driving_and_gentle_turns_alone) {
  WheelSpeeds a = mixSkidSteerManual(0.5f, 0.2f, 1.0f, 0.75f);  // driving: unchanged
  WheelSpeeds b = mixSkidSteer(0.5f, 0.2f, 1.0f);
  CHECK(a.fl == b.fl && a.fr == b.fr);
  WheelSpeeds g = mixSkidSteerManual(0.0f, 0.15f, 1.0f, 0.75f);  // small joystick nudge: stays proportional
  CHECK_NEAR(g.fl, 0.15, 1e-6);
  WheelSpeeds f = mixSkidSteerManual(0.0f, 0.6f, 0.8f, 0.0f);  // floor 0 = feature off
  CHECK_NEAR(f.fl, 0.48, 1e-6);
  WheelSpeeds z = mixSkidSteerManual(0.0f, 0.9f, 0.0f, 0.75f);  // limit 0 still means stopped
  CHECK(z.fl == 0.0f && z.fr == 0.0f);
}

TEST(counter_rotating_turn_becomes_a_full_spin) {
  // joystick about 60 degrees from straight ahead, clockwise: left forward, right reversing slowly
  WheelSpeeds a = mixSkidSteerManual(0.3f, 0.6f, 0.8f, 0.75f);
  CHECK_NEAR(a.fl, 0.75, 1e-6);
  CHECK_NEAR(a.rr, -0.75, 1e-6);
  WheelSpeeds b = mixSkidSteerManual(0.3f, -0.6f, 0.8f, 0.75f);  // the same, anticlockwise
  CHECK_NEAR(b.fl, -0.75, 1e-6);
  CHECK_NEAR(b.fr, 0.75, 1e-6);
  WheelSpeeds c = mixSkidSteerManual(-0.3f, 0.6f, 0.8f, 1.0f);  // reversing with a sharp turn: still a spin at the floor
  CHECK(c.fl * c.fr < 0.0f);
  CHECK_NEAR(fabsf(c.fl), 1.0, 1e-6);
  // both sides forward (a normal arc, inside 45 degrees): untouched
  WheelSpeeds d = mixSkidSteerManual(0.6f, 0.35f, 0.8f, 0.75f);
  WheelSpeeds e = mixSkidSteer(0.6f, 0.35f, 0.8f);
  CHECK(d.fl == e.fl && d.fr == e.fr);
}

TEST(pivot_floor_never_exceeds_full_scale_or_trusts_garbage) {
  WheelSpeeds h = mixSkidSteerManual(0.0f, 1.0f, 1.0f, 5.0f);
  CHECK(fabsf(h.fl) <= 1.0f && fabsf(h.fr) <= 1.0f);
  WheelSpeeds n = mixSkidSteerManual(NAN, 0.8f, 1.0f, 0.75f);
  CHECK(n.fl == 0.0f || fabsf(n.fl) <= 1.0f);
  WheelSpeeds m = mixSkidSteerManual(0.0f, NAN, 1.0f, 0.75f);
  CHECK(m.fl == 0.0f && m.fr == 0.0f);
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
