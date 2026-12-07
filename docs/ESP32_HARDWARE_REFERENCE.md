# ESP32 hardware reference: agri surveying rover

For Dr. Aamir, to write his own firmware for the rover. Status of this document: December 2026, firmware v0.5.4.
Everything marked **(measured)** was checked on the real rover. Everything marked **(spec)** comes from the datasheet or the EDD.
Everything marked **(assumed)** is a guess and should be checked before you rely on it.

Repository: `hussain-azmat/agri-surveying-robot` (public). Pin source of truth in code: `Software/Common/Src/config.h`.
No passwords or access codes are in this document: the rover's WiFi/control access code is stored in the ESP32's flash and
shown on its setup page, so ask Azmat for it.

---

## 1. The rover in one paragraph

A four-wheel skid-steer rover. One ESP32-WROOM-32 DevKit reads an MPU6050 (gyro and accelerometer) and a u-blox NEO-6M GPS,
drives four DC gear motors through four L298N modules (one motor per module), and serves a control web page over WiFi.
It is powered by a 3S5P Li-ion pack (12.1 V at rest). It weighs about **5 kg as tested** (about 8 kg with the solar panel and top
sheet fitted). The test surface so far is smooth marble.

## 2. The ESP32 board

| Item | Value |
|---|---|
| Module | ESP32-WROOM-32 on a DevKit board, 4 MB flash, dual core 240 MHz |
| USB-serial chip | CP210x (appears as a COM port; COM8 on Azmat's PC) |
| Arduino core | **arduino-esp32 3.1.3** (the code needs core 3.x: LEDC is used through the pin-based API `ledcAttach(pin, hz, bits)`) |
| Board selection | "ESP32 Dev Module", FQBN `esp32:esp32:esp32` |
| Serial | 115200 baud, one JSON object per line (status, IMU every 0.5 s, GPS every 1 s) |
| Flash layout | `Software/Rover/Src/partitions.csv`: nvs 0x9000, otadata 0xe000, app0 0x10000 (1.5 MB), app1 0x190000 (1.5 MB), spiffs 0x310000 (0.9 MB) |
| Updates | over the air from GitHub, or over USB (see section 11) |

## 3. Pin map (as built, December 2026)

The same table is in `Software/Common/Src/config.h`. The build fails if two functions share a pin.

| Function | GPIO | Direction | Notes |
|---|---|---|---|
| FL motor driver IN1 / IN2 | 25 / 26 | output (PWM) | front-left |
| FR motor driver IN1 / IN2 | 27 / 14 | output (PWM) | front-right. GPIO 14 pulses at reset (see section 9) |
| RL motor driver IN1 / IN2 | 32 / 33 | output (PWM) | rear-left |
| RR motor driver IN1 / IN2 | 18 / 19 | output (PWM) | rear-right |
| Motor driver EN pins | not connected to the ESP32 | | the L298N **EN jumpers are fitted** (EN always high). The listed EN GPIOs 13, 23, 4, 16 in `config.h` are not driven |
| MPU6050 SDA / SCL | 21 / 22 | I2C, 400 kHz | address 0x68 |
| GPS NEO-6M TX to ESP32 | 16 (UART2 RX2) | input | |
| GPS NEO-6M RX from ESP32 | 17 (UART2 TX2) | output | used to configure the module |
| Battery voltage sense | 35 (ADC1, input only) | input | **not fitted** (no divider yet), disabled in firmware |
| WiFi setup button | 15 | input, to GND | hold about 5 s at power-up |
| Status LED | 2 | output | on-board LED |

Wheel order everywhere in the code: 0 = front-left, 1 = front-right, 2 = rear-left, 3 = rear-right.

## 4. Motor drivers: how they are driven

Four **L298N** boards, **one motor per board** (only one channel used on each).
The EN jumpers are fitted, so the ESP32 never touches EN. Speed is PWM on the IN pin of the direction of travel, and the other
IN pin is held LOW.

| Command | IN1 | IN2 |
|---|---|---|
| forward (raw, before wheel inversion) | PWM | LOW |
| reverse | LOW | PWM |
| stop | LOW | LOW |

* **PWM:** 10 kHz, 10 bits (0 to 1023), through `ledcAttach(pin, 10000, 10)`.
* **Duty from speed:** speed 0 to 0.02 is zero. Above that, `duty = 0.18 + 0.82 * speed` (0.18 is the smallest duty at which the
  GA25-370 turns at all). Speed 1.0 is 100% duty. **(measured)** that no wheel turns below about 18% duty.
* **Wheel inversion (measured, bench, wheels off the ground):** a forward command made the front wheels turn backward, so
  `WHEEL_INVERT = {FL true, FR true, RL false, RR false}`. For a forward command, RL and RR use IN1; FL and FR use IN2.
* **Ramp:** the commanded speed slews at 2.5 per second (full scale in 0.4 s); a reduction toward zero is applied 3 times faster.
  A stop writes zero to every pin immediately.
* **L298N losses:** the L298N drops about 2.5 to 3 V at 1.5 to 2 A. This is a quarter of the torque of a 12 V motor
  (see section 8) and is the largest single hardware loss in the rover.

Planned change: two **IBT_2 (BTS7960)** boards (low-resistance MOSFET drivers) on the front wheels, to be wired as RPWM to the old IN1
pin, LPWM to the old IN2 pin, R_EN and L_EN to the logic supply, B+ and B- to the pack. The firmware does not need to change for this
(same PWM-on-IN scheme).

## 5. Motors and mechanics

| Item | Value |
|---|---|
| Motor | GA25-370 12 V DC gear motor, four of them **(spec, EDD v0.6)** |
| No-load speed | about 280 RPM, no-load current 0.07 to 0.10 A |
| Rated load | 0.3 to 0.6 A, rated torque 0.049 N.m, about 217 RPM |
| Stall | 1.8 A to 4.0 A (range in the datasheets; Azmat's motors are believed to be about 1.8 A), stall torque 0.216 N.m (2.0 to 2.4 kg.cm) |
| Gear ratio | about 21.3:1 |
| Wheels | 125 mm diameter (ground clearance matters: no smaller wheels) |
| Mass | about 5 kg as tested, 8 kg complete. Chassis, wheels and motors alone are 1.6 kg **(spec)** |
| Track / wheelbase | about 0.25 m / 0.30 m **(assumed)** |

## 6. Power

```
3S5P Li-ion pack, 12.13 V at rest ──┬── 4 x L298N motor supply (12 V, direct, no boost converter)
                                    └── LM2596 buck converter (LED on) ── 5 V ── ESP32 5V/VIN, MPU6050, GPS
```

* There was a boost converter (12 V to 13.9 V) in front of the drivers. It could not supply the motor current, the supply sagged
  and the ESP32 reset, so Azmat **removed it (December 2026)**.
* **Brownouts still happen when the motors stall** against something (reset reason `BROWNOUT` was seen once after the rover was
  pushed into a wall). Suggested fix: a 1000 to 2200 uF, 25 V low-ESR capacitor across the buck input, plus checking the
  switch, fuse holder and XT60 connector for loose contacts **(not yet done)**.
* Battery voltage is not measured (no divider on GPIO 35). See `docs/PINOUT.md` for the 33 k / 10 k divider that was planned.

## 7. Sensors

### MPU6050 (IMU), I2C 0x68, SDA 21, SCL 22
* Configuration used by the firmware: wake with PWR_MGMT_1 = 0x01; sample rate divider 9 (100 Hz); DLPF config 3 (about 44 Hz,
  reduces motor vibration); gyro full scale +-500 deg/s (register 0x1B = 0x08); accelerometer +-4 g (0x1C = 0x08). Data from 0x3B, 14 bytes.
* **Mounting:** flat, +Z up, +X toward the front. **Yaw rate, clockwise positive = minus gyro Z.** (measured: right pivots increase the yaw.)
* Gyro bias is measured for about 3 s at start-up with the rover still. After power-on the status page reports the sensor OK after about a minute **(measured)**.
* **Reliability warning (measured):** in December 2026 the MPU6050 stopped answering on the I2C bus for hours (the board LED stayed
  on, so it had power). After the wires were reseated it worked again. A loose Dupont or crimped connection is the likely cause.
  The firmware retries once a second and prints `IMU recovered`. Solder or lock the four wires before relying on the gyro.

### GPS u-blox NEO-6M, UART2
* Wired to GPIO 16 (ESP32 RX) and 17 (ESP32 TX), 3.3 V logic.
* The module powers up at 9600 baud. The firmware switches it to **38400 baud, 5 Hz, GGA and RMC only**, at every boot (the settings are not saved in the module).
* Typical result: no fix indoors. Needs a clear sky and the antenna outside the metal chassis.

## 8. What has been measured about driving (so you do not repeat it)

* **Straight driving works** (measured, v0.5.x, 1 to 2 s runs): forward and back change the heading by 0 to 1 degree. The gyro
  heading hold (section 10) is what keeps it straight.
* **Turning does not work with the current motors and drivers (measured).** The inside wheels stopped, running slowly forward or
  reversing: the rover rotates at most about 1 degree/s. A sweep of the inside-wheel speed from +0.8 to -0.5 (v0.5.3, marble, 12 turns)
  never gave more than 1 degree/s, and the jerks and hum are the motors stalling.
* **Why (calculated):** one wheel gives about `0.216 N.m / 0.0625 m = 3.5 N` at stall at 12 V, about 2.7 N through the L298N. A four-wheel
  skid-steer rover of about 5 kg needs about 4 to 6 N per wheel to slide the tyres sideways. Straight driving needs only about 1 N per wheel.
* **What would fix turning, ranked by thrust per wheel:** 4 x IBT_2 drivers about 3.4 N; the same motor with a slower, higher-torque gearbox
  (about 140 RPM) about 5.4 N; both together about 6.8 N. A smaller wheel would also help but the ground clearance does not allow it.
* Dr. Aamir's decision (December 2026): straight driving first; for turns, only drive the outside wheels (the inside wheels stopped, nothing
  reversing); sharper turns later.

## 9. Known hardware issues

1. **No pull-downs on the motor driver inputs.** For about 200 ms after power-on (and during a watchdog reset) the IN pins float and
   GPIO 14 pulses, so a wheel can twitch at power-up. Fit 10 k pull-downs from each of the 8 IN pins to GND.
2. **Brownout when the motors stall** (section 6).
3. **IMU I2C connection** (section 7).
4. No battery voltage measurement, no current measurement, no wheel encoders.
5. GPS has no fix indoors (expected).

## 10. How the current firmware drives (v0.5.4)

* **Control loop:** a 100 Hz task (10 ms) reads the IMU and GPS, runs the safety logic, and sets the four wheel speeds (a FreeRTOS task pinned to core 1, priority 3). The web server, WiFi and OTA run in the Arduino loop on core 1's neighbour tasks and never touch the motors directly.
* **Manual driving** has four moves at full power (`MANUAL_POWER = 1.0`): commands under 0.3 are ignored. Forward and back drive all four wheels
  at 100%. Left and right drive only the outside wheels at 100% and the inside wheels at `TURN_INNER_SPEED` (0 = stopped). Diagonal commands are
  arcs with the slower side no lower than 60%. The command times out after 0.5 s without a new drive command (the page sends 10 per second).
* **Heading hold (straight driving only):** a controller on the gyro yaw rate and on the angle turned since the run began; the correction slows the
  side that is running away. `c = ff + kp*rate + ki*angle + kii*integral(angle)`, limited to 0.4. The correction at the end of a run is remembered
  separately for forward and for back, so the next run starts compensated. All of these can be changed live (section 12).
* **Stall guard (turns only):** if a turn is commanded for 1.5 s and the yaw rate stays under 6 degrees/s, the motors are cut until the button is released.
* **Safety:** the rover is DISARMED at power-up. Arming is required before any motion; the stop button disarms. Motion stops if commands stop for about 0.5 s.

### Minimal ideas if you write your own code

```cpp
// Motor, as built: PWM on IN1 or IN2, EN jumpered (arduino-esp32 3.x).
const int IN1[4] = {25, 27, 32, 18}, IN2[4] = {26, 14, 33, 19};   // FL FR RL RR
const bool INV[4] = {true, true, false, false};
void setup() {
  for (int w = 0; w < 4; w++) { pinMode(IN1[w], OUTPUT); digitalWrite(IN1[w], LOW); pinMode(IN2[w], OUTPUT); digitalWrite(IN2[w], LOW);
                                ledcAttach(IN1[w], 10000, 10); ledcAttach(IN2[w], 10000, 10); }
}
void wheel(int w, float speed) {                      // speed -1..1
  if (INV[w]) speed = -speed;
  uint32_t duty = fabsf(speed) < 0.02f ? 0 : (uint32_t)((0.18f + 0.82f * fminf(fabsf(speed), 1.0f)) * 1023);
  ledcWrite(IN1[w], speed > 0 ? duty : 0);
  ledcWrite(IN2[w], speed < 0 ? duty : 0);
}
// IMU: Wire.begin(21, 22, 400000); the yaw rate (clockwise positive, deg/s) is minus the gyro Z (rad/s * 57.2958), after bias removal.
// GPS:  Serial2.begin(38400, SERIAL_8N1, 16, 17);   // after the module has been switched from 9600 (see Software/GPS/Src/gps.cpp)
```

## 11. Building, flashing and the HTTP API

* **Build:** CI compiles with arduino-cli (core 3.1.3, FQBN `esp32:esp32:esp32`, partitions from `Software/Rover/Src/partitions.csv`) when `FW_VERSION`
  in `config.h` is raised, and publishes `ota/version.txt` and `ota/firmware.bin`. The rover installs a newer version over WiFi when it is disarmed
  (GitHub's unauthenticated limit of 60 requests an hour per public IP can delay this).
* **USB flash (battery OFF first):**
  `python -m esptool --chip esp32 --port COM8 erase_region 0xe000 0x2000`, then
  `python -m esptool --chip esp32 --port COM8 --baud 460800 write_flash 0x10000 firmware.bin`.
  This keeps the saved WiFi, the access code and the logs.
* **HTTP API** (port 80, every call needs `k=<access code>`): `GET /api/status`, `POST /api/arm`, `/api/disarm`, `/api/stop`,
  `/api/drive?t=<-1..1>&s=<-1..1>` (t = throttle, s = turn, positive right; send at 10 Hz), `/api/ota/install`, `/api/imu/calibrate`, `/api/bench?w=<0..3>&v=<-0.5..0.5>`
  (disarmed only, one wheel for a second), `/api/tune` (section 12). Status fields include `ver`, `mode`, `reason`, `up`, `rst` (last reset reason:
  POWERON, SW, BROWNOUT, ...), `imu{ok, yaw, tilt, noise}`, `wheels`, `drift{ok,deg,s}`, `hold{c,err}`, `tune{...}`.

## 12. Live tuning (v0.5.4, lost at reboot)

`POST /api/tune?k=<code>&...`, any combination of: `inner` (-1..1, inside-wheel speed in left/right turns), `hold` (0/1), `ff` (0/1),
`kp`, `ki`, `kii`, `maxc` (0..0.8), `settle` (seconds), or `reset=1` for all defaults. Out-of-range values are clamped. `GET /api/status` shows the
current values under `tune` and what the hold is doing under `hold`.

## 13. Open items

* Wire the two IBT_2 drivers to FL and FR and repeat the turn tests.
* Add the buck-input capacitor; check the high-current connections.
* Solder the MPU6050 wires.
* Fit the 10 k pull-downs on the motor inputs.
* Decide on the slower gearbox for a real turn on the spot.
