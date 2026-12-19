#pragma once
#include <Arduino.h>

// ==========================================
// 1. FIRMWARE VERSION (Bump this when pushing an OTA update)
// ==========================================
#define FIRMWARE_VERSION "1.0.0"

// ==========================================
// 2. GITHUB (non-secret). WiFi name, password and the token are NOT here: see credentials.h / secrets.h
// ==========================================
// The rover talks ONLY to this branch: firmware/version.txt, firmware/rover.bin, logs/run_*.csv
const char* GITHUB_OWNER  = "hussain-azmat";
const char* GITHUB_REPO   = "agri-surveying-robot";
const char* GITHUB_BRANCH = "standalone-survey";

// Paths inside the branch above
const char* OTA_VERSION_PATH = "firmware/version.txt";
const char* OTA_BINARY_PATH  = "firmware/rover.bin";

// ==========================================
// 3. HARDWARE PINOUT (From repo config.h)
// ==========================================
// Wheel order: 0 = FL, 1 = FR, 2 = RL, 3 = RR
const int MOTOR_IN1[4]     = {25, 27, 32, 18};
const int MOTOR_IN2[4]     = {26, 14, 33, 19};
const bool WHEEL_INVERT[4] = {true, true, false, false};
const float WHEEL_TRIM[4]  = {1.00f, 1.03f, 1.00f, 1.03f};
const int STEER_SIGN       = 1;

// MPU6050 I2C
const int SDA_PIN  = 21;
const int SCL_PIN  = 22;
const int MPU_ADDR = 0x68;

// NEO-6M GPS UART2
const int GPS_RX_PIN      = 16;
const int GPS_TX_PIN      = 17;
const uint32_t GPS_BAUD   = 38400;

// Status LED
const int STATUS_LED = 2;

// ==========================================
// 4. DRIVE, PID & LOGGING TUNING
// ==========================================
const int PWM_FREQ = 10000;
const int PWM_RES  = 10;
const int PWM_MAX  = 1023;

const int BASE_PWM = 540;
const int MIN_PWM  = 360;
const int MAX_PWM  = 820;

const unsigned long RUN_SECONDS     = 60;
const unsigned long LOG_INTERVAL_MS = 200; // 5 Hz CSV rows

float Kp = 55.0f;
float Ki = 6.00f;
float Kd = 10.0f;

// GPS Fusion Thresholds
const float GPS_MIN_SPEED_MPS = 0.35f;
const float GPS_MAX_HDOP      = 3.0f;
const int   GPS_MIN_SATS      = 5;
const float GPS_FUSION_ALPHA  = 0.04f;
