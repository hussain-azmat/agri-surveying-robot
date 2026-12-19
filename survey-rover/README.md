# survey-rover: standalone straight-drive + sensor-logging firmware

A second, self-contained firmware for the same rover hardware (pins in `../docs/ROVER_PINOUT_FOR_DEVELOPERS.md`).
It is independent of the full firmware in `Software/` and can be deleted without affecting it.

On battery power-up it checks OTA, verifies the MPU6050, calibrates the gyro, drives straight with a gyro PID for
`RUN_SECONDS`, then uploads a CSV log (IMU + GPS, 5 Hz) to GitHub.

## Where things live

| Place | What |
|---|---|
| `main`, this folder | the code |
| branch `standalone-survey` | **only what the rover touches:** `firmware/version.txt`, `firmware/rover.bin`, `logs/run_*.csv` |

The rover never reads or writes `main`. Its commits cannot clash with code commits, and the full firmware's CI
(`main` only) is not involved.

## Secrets: nothing secret is in Git or in the released binary

WiFi name/password and the GitHub token live in the rover's flash (NVS).

1. Copy `secrets.example.h` to `secrets.h` (git-ignored) and fill it in. Use a fine-grained token limited to this repo,
   Contents: read and write.
2. Flash the sketch from this folder over USB (Arduino IDE: ESP32 Dev Module). With `secrets.h` present, every boot copies the
   values into flash.
3. The OTA release is built **without** `secrets.h` (see below), so the public `rover.bin` carries no credentials, and an OTA
   update keeps using what is already in flash.

## Releasing an OTA update

1. Change the code, bump `FIRMWARE_VERSION` in `config.h`.
2. `python tools/publish_survey.py` (from the repo root). It builds the release image, refuses to go on if any `secrets.h`
   value appears in it, and commits `firmware/version.txt` + `firmware/rover.bin` to `standalone-survey`.
3. The rover updates at its next power-up when it is on the configured Wi-Fi.

## Logs

Each run uploads `logs/run_YYYYMMDD_HHMMSS.csv` to `standalone-survey`. Columns: `time_ms, yaw_deg, gyro_z_dps, ax_g, ay_g,
az_g, l_pwm, r_pwm, gps_fix, sats, hdop, lat, lon, speed_mps, course_deg`.

## Removing it

Delete this folder and `tools/publish_survey.py`, and delete the `standalone-survey` branch. Nothing else refers to them.
