#pragma once
#include <Wire.h>
#include <math.h>
#include "config.h"

float gyroZ_offset = 0.0f;
float currentYaw   = 0.0f;
float latestAx = 0, latestAy = 0, latestAz = 0, latestGz = 0;

struct GpsData {
  bool validFix     = false;
  int satellites    = 0;
  float hdop        = 99.9f;
  double lat        = 0.0;
  double lon        = 0.0;
  float speedMps    = 0.0f;
  float courseDeg   = 0.0f;
  bool hasRefCourse = false;
  float refCourseDeg = 0.0f;
} gps;

char nmeaBuf[128];
uint8_t nmeaIdx = 0;

// --- GPS Helpers ---
float wrap180(float deg) {
  while (deg > 180.0f)  deg -= 360.0f;
  while (deg < -180.0f) deg += 360.0f;
  return deg;
}

double nmeaToDecimal(const char* val, char hemi) {
  if (!val || !*val) return 0.0;
  double raw = atof(val);
  int deg = (int)(raw / 100.0);
  double min = raw - (deg * 100.0);
  double dec = deg + (min / 60.0);
  if (hemi == 'S' || hemi == 'W') dec = -dec;
  return dec;
}

bool verifyChecksum(const char* sentence) {
  const char* star = strchr(sentence, '*');
  if (!star || strlen(star) < 3) return false;
  uint8_t calc = 0;
  for (const char* p = sentence + 1; p < star; p++) calc ^= (uint8_t)(*p);
  return calc == (uint8_t)strtol(star + 1, nullptr, 16);
}

void parseNMEA(char* line) {
  if (line[0] != '$' || !verifyChecksum(line)) return;
  char* star = strchr(line, '*');
  if (star) *star = '\0';

  char* fields[20];
  int count = 0;
  char* p = line;
  while (p && count < 20) {
    fields[count++] = p;
    p = strchr(p, ',');
    if (p) *p++ = '\0';
  }

  if (count >= 9 && strstr(fields[0], "GGA")) {
    int fixQ = atoi(fields[6]);
    gps.satellites = atoi(fields[7]);
    gps.hdop = (*fields[8]) ? atof(fields[8]) : 99.9f;
    gps.validFix = (fixQ > 0 && gps.satellites >= GPS_MIN_SATS && gps.hdop <= GPS_MAX_HDOP);
  }

  if (count >= 9 && strstr(fields[0], "RMC")) {
    if (fields[2][0] == 'A' && *fields[3] && *fields[5]) {
      gps.lat = nmeaToDecimal(fields[3], fields[4][0]);
      gps.lon = nmeaToDecimal(fields[5], fields[6][0]);
      gps.speedMps = atof(fields[7]) * 0.514444f;
      if (*fields[8]) gps.courseDeg = atof(fields[8]);

      if (gps.validFix && gps.speedMps >= GPS_MIN_SPEED_MPS) {
        if (!gps.hasRefCourse) {
          gps.refCourseDeg = wrap180(gps.courseDeg - currentYaw);
          gps.hasRefCourse = true;
        } else {
          float gpsRelativeYaw = wrap180(gps.courseDeg - gps.refCourseDeg);
          float yawDiff = wrap180(gpsRelativeYaw - currentYaw);
          currentYaw += GPS_FUSION_ALPHA * yawDiff;
        }
      }
    }
  }
}

void pollGPS() {
  while (Serial2.available()) {
    char c = (char)Serial2.read();
    if (c == '\r') continue;
    if (c == '\n') {
      nmeaBuf[nmeaIdx] = '\0';
      if (nmeaIdx > 6) parseNMEA(nmeaBuf);
      nmeaIdx = 0;
    } else if (nmeaIdx < sizeof(nmeaBuf) - 1) {
      nmeaBuf[nmeaIdx++] = c;
    } else {
      nmeaIdx = 0;
    }
  }
}

// --- MPU6050 Helpers ---
bool writeReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission(true) == 0;
}

bool readRegs(uint8_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)MPU_ADDR, n, (bool)true) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

bool readIMU() {
  uint8_t b[14];
  if (!readRegs(0x3B, b, 14)) return false;
  latestAx = (int16_t)((b[0] << 8) | b[1]) / 16384.0f;
  latestAy = (int16_t)((b[2] << 8) | b[3]) / 16384.0f;
  latestAz = (int16_t)((b[4] << 8) | b[5]) / 16384.0f;
  latestGz = (int16_t)((b[12] << 8) | b[13]) / 131.0f;
  return true;
}

int verifyMPU() {
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);

  bool found = false;
  for (int k = 0; k < 15 && !found; k++) {
    Wire.beginTransmission(MPU_ADDR);
    found = (Wire.endTransmission(true) == 0);
    if (!found) {
      digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
      delay(200);
    }
  }
  if (!found) return 1;

  uint8_t who = 0;
  if (!readRegs(0x75, &who, 1)) return 1;
  if (who != 0x68 && who != 0x70 && who != 0x72 && who != 0x98) return 2;

  if (!writeReg(0x6B, 0x00)) return 1;
  writeReg(0x1A, 0x04); // 20 Hz DLPF
  delay(500);

  if (!readIMU()) return 3;
  float mag = sqrtf(latestAx * latestAx + latestAy * latestAy + latestAz * latestAz);
  if (mag < 0.85f || mag > 1.15f) return 3;

  return 0;
}

bool calibrateGyro() {
  bool stable = false;
  while (!stable) {
    float sum = 0.0f, minVal = 9999.0f, maxVal = -9999.0f;
    const int samples = 400;
    int fails = 0;

    for (int i = 0; i < samples; i++) {
      pollGPS();
      if (!readIMU()) {
        if (++fails > 20) return false;
        delay(5);
        continue;
      }
      sum += latestGz;
      if (latestGz < minVal) minVal = latestGz;
      if (latestGz > maxVal) maxVal = latestGz;
      if (i % 50 == 0) digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
      delay(5);
    }

    if ((maxVal - minVal) < 1.5f) {
      gyroZ_offset = sum / (samples - fails);
      stable = true;
    } else {
      delay(300);
    }
  }
  return true;
}
