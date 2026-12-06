Motors  -  four wheel drivers (one L298N module per wheel)
==========================================================

WHAT IT DOES
  Skid-steer drive: a throttle and a turn command become left / right wheel speeds (the mixer scales both sides down
  together when the sum would exceed full scale, so the turn radius is kept). Each wheel has IN1 / IN2 for direction
  and PWM for speed; speeds change through a slew-rate limiter, and an immediate stop sets targets and outputs to zero
  this instant (no ramp). NaN or infinite commands mean "stop". motorsBegin() is the first thing setup() calls: every
  IN pin (and EN pin, if wired) is forced LOW before anything else can run.
  TWO WIRING MODES, set by MOTOR_EN_WIRED in config.h:
    false (AS BUILT): the L298N EN jumpers are fitted, EN is always high, and the speed PWM goes on the IN pin of the
                      direction of travel (the other IN stays LOW). Nothing gates the drivers while the chip boots,
                      so keep the wheels off the ground; GPIO 14 (FR IN2) also pulses briefly at every reset.
    true  (after a rewire): jumpers removed, EN wires to GPIO 13 / 23 / 4 / 16 with 10 k pull-downs; EN carries the PWM
                      and is the "off at boot" gate (EN is dropped to zero BEFORE any direction change).

FOLDER
  Src/motors.h, motors.cpp   the module (the mixer in motors.h is plain C++; the pin driver is Arduino-only)
  Src/motors.ino             the Motors bench sketch: spin one wheel for 1 s per key press, nothing else
  Bin/motors.bin             the bench sketch, compiled (flash instructions in Software/MPU/Readme.txt, same commands)
  Test/test_motors.cpp       laptop unit tests of the mixer

HARDWARE   (pins in Software/Common/Src/config.h, wiring notes in docs/PINOUT.md)
                FL    FR    RL    RR
       IN1      25    27    32    18
       IN2      26    14    33    19
       EN(PWM)  13    23     4    16     <- ONLY if MOTOR_EN_WIRED (not as built; GPIO 16 is the GPS receive pin now)
  As built: EN jumpers fitted, no EN wires, FL on channel A (IN1/IN2), FR and RL on channel B (IN3/IN4), RR on channel A.
  After a rewire: remove the EN jumpers, wire the EN pins above, fit 10 k pull-downs from each EN pin to GND, move the
  GPS receive wire off GPIO 16 (config.h refuses to build otherwise) and set MOTOR_EN_WIRED true.
  If a wheel turns the wrong way, set it in WHEEL_INVERT (config.h) or swap that motor's two wires.

BUILD AND FLASH THE BENCH
  python tools/build_firmware.py motors --out build/bench/motors   (or open build/stage/motors/motors.ino in the IDE)
  WHEELS OFF THE GROUND. Serial monitor 115200: key 1-4 = FL FR RL RR forward for 1 s at 40%, 5-8 = reverse, s = stop.

PASS CRITERIA   (details in Test/ON_ROVER_TEST.txt)
  - Each key turns exactly the wheel it names, forward for 1-4 and backward for 5-8, for about 1 s.
  - Nothing twitches when you press reset 10 times with the monitor open (the pull-downs work).
  - Find the lowest PWM at which each wheel really turns and compare it with MOTOR_MIN_DUTY (0.18); adjust in config.h.

RUN THE LAPTOP TESTS
  bash tools/test_host.sh            (or tools\test_host.ps1 on Windows; needs g++)
