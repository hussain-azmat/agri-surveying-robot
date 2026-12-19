#include "config.h"
#include "credentials.h"
#include "motors.h"
#include "sensors.h"
#include "github_sync.h"

float targetYaw  = 0.0f;
float integral   = 0.0f;
float prevError  = 0.0f;
unsigned long lastTime   = 0;
unsigned long runStartMs = 0;
unsigned long lastLogMs  = 0;
int gyroFailStreak = 0;

String csvLog;

void failStop(int code) {
  stopAllMotors();
  while (true) {
    for (int i = 0; i < code; i++) {
      digitalWrite(STATUS_LED, HIGH);
      delay(250);
      digitalWrite(STATUS_LED, LOW);
      delay(250);
    }
    delay(1500);
  }
}

void finishRun() {
  stopAllMotors();
  Serial.println("Run finished. Uploading telemetry CSV to GitHub...");
  bool ok = uploadCsvToGitHub(csvLog);

  // Double quick blink = GitHub upload OK | Slow 1s blink = Upload failed
  while (true) {
    if (ok) {
      digitalWrite(STATUS_LED, HIGH); delay(150);
      digitalWrite(STATUS_LED, LOW);  delay(150);
      digitalWrite(STATUS_LED, HIGH); delay(150);
      digitalWrite(STATUS_LED, LOW);  delay(1500);
    } else {
      digitalWrite(STATUS_LED, HIGH); delay(1000);
      digitalWrite(STATUS_LED, LOW);  delay(1000);
    }
  }
}

void setup() {
  pinMode(STATUS_LED, OUTPUT);
  Serial.begin(115200);
  Serial2.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

  initMotors();
  stopAllMotors();
  loadCredentials();  // WiFi + token from the rover's flash (see credentials.h)

  // 1. Check GitHub for newer firmware & auto-flash before moving
  checkAndApplyOTA();

  // 2. Prepare 32 KB RAM CSV buffer
  csvLog.reserve(32768);
  csvLog = "time_ms,yaw_deg,gyro_z_dps,ax_g,ay_g,az_g,l_pwm,r_pwm,gps_fix,sats,hdop,lat,lon,speed_mps,course_deg\n";

  // 3. Verify & calibrate MPU6050
  const int err = verifyMPU();
  if (err) failStop(err);

  if (!calibrateGyro()) failStop(3);

  // 4. Solid LED for 3 s = about to drive
  digitalWrite(STATUS_LED, HIGH);
  delay(3000);

  currentYaw = 0.0f;
  targetYaw  = 0.0f;
  integral   = 0.0f;
  prevError  = 0.0f;
  lastTime   = micros();
  runStartMs = millis();
  lastLogMs  = runStartMs;
}

void loop() {
  unsigned long nowMs = millis();
  if (nowMs - runStartMs >= RUN_SECONDS * 1000UL) finishRun();

  pollGPS();

  unsigned long nowUs = micros();
  float dt = (nowUs - lastTime) / 1000000.0f;
  if (dt < 0.01f) return; // 100 Hz control loop
  lastTime = nowUs;

  if (readIMU()) {
    gyroFailStreak = 0;
  } else {
    if (++gyroFailStreak >= 10) failStop(4);
    return;
  }

  float gyroZ = latestGz - gyroZ_offset;
  if (fabsf(gyroZ) < 0.05f) gyroZ = 0.0f;
  currentYaw += gyroZ * dt;

  // PID Calculation
  float error = targetYaw - currentYaw;
  integral = constrain(integral + error * dt, -100.0f, 100.0f);
  float derivative = (error - prevError) / dt;
  prevError = error;

  float correction = STEER_SIGN * ((Kp * error) + (Ki * integral) + (Kd * derivative));

  int leftSpeed  = constrain((int)(BASE_PWM - correction), MIN_PWM, MAX_PWM);
  int rightSpeed = constrain((int)(BASE_PWM + correction), MIN_PWM, MAX_PWM);

  setDriveSpeeds(leftSpeed, rightSpeed);

  // Append CSV row every 200 ms (5 Hz)
  if (nowMs - lastLogMs >= LOG_INTERVAL_MS) {
    lastLogMs = nowMs;
    char row[160];
    snprintf(row, sizeof(row),
             "%lu,%.2f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%d,%.1f,%.6f,%.6f,%.2f,%.1f\n",
             nowMs - runStartMs, currentYaw, gyroZ,
             latestAx, latestAy, latestAz,
             leftSpeed, rightSpeed,
             gps.validFix ? 1 : 0, gps.satellites, gps.hdop,
             gps.lat, gps.lon, gps.speedMps, gps.courseDeg);
    csvLog += row;
  }
}
