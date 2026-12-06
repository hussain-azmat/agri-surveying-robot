# Pin map

**Source of truth:** the running sketch `surveying_robot.ino` (Oct 10 2026, repo `hussain-azmat/surveying_robot`) and
EDD V0.5: **four separate L298N modules, one per wheel.** Older schematics in that repo show other generations
(Aug 19: four BTS7960; Sep 8 "FINAL SCHEMA": two L298N modules, one per side) and should be treated as superseded.

The pins live in `Software/Common/Src/config.h`. The build **fails** if two functions share a GPIO, if a motor EN pin is a
flash, input-only or boot-sensitive pin, or if an IN pin is one of the boot-strapping pins (tests prove it rejects the
sketch's original clash, see below).

## As built (Nov 2026): this is what the rover's firmware is set up for

Reported from the physical rover, and what `config.h` now matches:

* **Motors:** the L298N **EN jumpers are fitted** and no ESP32 pin goes to any EN. FL is on channel A (IN1/IN2), FR and RL on
  channel B (IN3/IN4), RR on channel A. The speed PWM therefore goes on the IN pin of the direction of travel
  (`MOTOR_EN_WIRED = false`). The EN pins in the table below are **not used**, and not driven.
* **GPS:** the module's TX goes to the board's **`RX2` = GPIO 16** and its RX to **`TX2` = GPIO 17** (wire order from the module:
  RX-pin wire to TX2, TX-pin wire to RX2, black GND, red VCC). `PIN_GPS_RX` is 16 (it was 34 in the original plan).
* **Not driven in this mode:** GPIO 13, 23, 4 and 16 as outputs. GPIO 16 is the GPS receive pin.
* **Known limits of this wiring:** nothing gates the drivers while the chip boots or resets (the IN pins float for ~200 ms,
  and GPIO 14, FR IN2, pulses at reset), so a wheel may twitch at power-up. **Wheels off the ground until proven.** Fit 10 k
  pull-downs from each of the 8 IN pins to GND if you want that to stop.

To go back to the design target (EN gated, jumpers removed), see Motors/Readme.txt.

| Function | GPIO | Notes |
|---|---|---|
| FL: IN1 / IN2 / EN | 25 / 26 / 13 | same as the sketch (EN not used as built) |
| FR: IN1 / IN2 / EN | 27 / 14 / 23 | same as the sketch (EN not used as built) |
| RL ("BL" in the sketch): IN1 / IN2 / EN | 32 / 33 / 4 | same as the sketch (EN not used as built) |
| RR ("BR" in the sketch): IN1 / IN2 / EN | 18 / 19 / **16** | **EN moved from 21, see below** (EN not used as built) |
| MPU6050 SDA / SCL | 21 / 22 | I2C, 400 kHz (every schematic puts it here) |
| GPS RX (ESP32 receives from GPS TX) | **16** (`RX2`) | as built; the original plan was GPIO 34 |
| GPS TX (ESP32 sends to GPS RX) | 17 | needed to configure the NEO-6M |
| Battery sense (ADC1) | 35 | input-only; needs a divider (below) |
| WiFi-setup button (to GND) | 15 | internal pull-up; hold ~5 s at power-up |
| Status LED | 2 | on-board LED |

## Wiring changes needed relative to the current sketch

1. **Move RR's EN wire from GPIO 21 to GPIO 16.** In the sketch `BR_EN = 21`, but GPIO 21 is also the I2C data line:
   `Wire.begin()` uses 21/22 by default and every schematic wires the MPU6050 to them. `pinMode(21, OUTPUT)` after
   `Wire.begin()` takes the pin away from I2C, so the IMU would stop answering after setup (and the sketch's own comment, "GPIO 22 is
   free for MPU6050 SCL", missed that SDA is 21 too). If your wiring is actually different (for example the IMU is not on 21), tell me
   and change `PIN_I2C_SDA` / `PIN_MOTOR_EN` in `config.h`: the build will tell you if the result still clashes.
2. **GPS**: as built, GPS TX is on GPIO 16 (`RX2`) and GPS RX on GPIO 17 (`TX2`). (The original plan was GPS TX on GPIO 34.)
3. **Battery divider** (optional, later): midpoint to GPIO 35.

## How each L298N module is driven

The sketch only switched EN on/off (full speed). The new firmware puts **PWM on EN** for speed control and uses IN1/IN2 for direction:

| Command | IN1 | IN2 | EN |
|---|---|---|---|
| forward | HIGH | LOW | PWM |
| reverse | LOW | HIGH | PWM |
| stop | LOW | LOW | 0 |

For this the L298N's **EN jumper must be removed** so the ESP32 pin is connected (the sketch already assumes that; the EDD's "EN jumpered
HIGH" note describes the earlier plan). EN is dropped to zero *before* any direction change, and cleared first on every stop.

If a wheel turns the wrong way on the bench, set its flag in `WHEEL_INVERT` (or swap that motor's two wires).

**Fit 10 k pull-down resistors from each of the 4 EN pins to GND.** With the jumper removed the EN inputs float, and EN is the gate
that keeps a driver off during the ~200 ms between power-on and the first line of `setup()`, and during any watchdog reset. (The IN pins
matter less: with EN low, nothing can move. GPIO 14, the FR IN2 line, emits a short PWM burst at boot for that reason.)

## Battery divider (not on the schematic yet)

For a 3S Li-ion pack (12.6 V full) use 33 k (top) and 10 k (bottom): ratio 4.3, about 2.9 V at the ADC when full. Then set
`BATT_SENSE_ENABLED 1` and trim `BATT_CAL_FACTOR` against a multimeter. Add a 100 nF capacitor from the ADC pin to GND.
For other packs recompute so full charge stays under ~3.0 V, and set `batt_low_v` / `batt_crit_v` in `config/rover.cfg`.

## GPS module

u-blox **NEO-6M** (`NEO-6M-0-001`) breakout with a small ceramic patch antenna on a u.FL cable (replaces the SMA active antenna
described in the EDD). Power it from 3.3 V or 5 V per the breakout; its TX output is 3.3 V logic. The firmware switches it to
38400 baud, 5 Hz, GGA+RMC only at every boot; nothing is saved in the module.

Antenna placement matters more than anything else for GPS quality: mount it **outside the steel chassis**, patch facing the sky,
**on a metal ground plane if you can**, and keep the cable away from the buck converters and motor leads. Judge it from the control
page: satellites, HDOP, and "GPS rate" should read about 5.0 Hz.

## Confirm the IMU pins

The IMU's I2C pins are `PIN_I2C_SDA` / `PIN_I2C_SCL` in `config.h` (default **GPIO 21 / 22**: where every schematic puts the MPU6050,
and what `Wire.begin()` used in your sketch). I could not see the physical wiring, so **please confirm it**. Open the serial monitor
(115200 baud) and reboot. The rover tells you which pins it uses and whether the IMU answered on them:

| Boot output | Meaning |
|---|---|
| `{"status":"INFO","message":"IMU I2C pins: SDA=GPIO21 SCL=GPIO22 ..."}` then `"MPU6050 Initialized Successfully"` | The IMU answers on those pins. Confirmed. |
| `"MPU6050 not found!..."` then `"no I2C device answers on SDA=GPIO21/SCL=GPIO22: check IMU power, ground, the two wires..."` | Nothing is on those pins: wrong pins, or the IMU is unpowered/unplugged. |
| `"...answers only with SDA and SCL SWAPPED: swap the two IMU wires..."` | The two wires are reversed. |
| `"I2C device answers at 0x69 ..."` / `"... is not an MPU6050 at 0x68"` | Something else (or the IMU with AD0 high, address 0x69) is on the bus. |

If the IMU is wired to other pins, change the two numbers in `config.h`; the build refuses to compile if another function (a motor EN,
for example) uses the same pin. Also confirm with a multimeter that **no motor EN or IN wire shares the IMU's SDA/SCL pin**: the original
sketch's `BR_EN` on GPIO 21 was exactly that mistake.

## IMU

MPU6050 mounted flat, chip +X toward the front of the rover, +Z up. If it is mounted differently, change the axis mapping in `imu.cpp`.
Keep the I2C wires short and away from the motor leads. (This firmware talks to the chip's registers directly instead of the Adafruit
library your sketch uses; both give the same data, and the first bench run will confirm it on your unit.)
