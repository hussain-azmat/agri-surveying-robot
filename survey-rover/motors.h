#pragma once
#include "config.h"

void initMotors() {
  for (int i = 0; i < 4; i++) {
    ledcAttach(MOTOR_IN1[i], PWM_FREQ, PWM_RES);
    ledcAttach(MOTOR_IN2[i], PWM_FREQ, PWM_RES);
    ledcWrite(MOTOR_IN1[i], 0);
    ledcWrite(MOTOR_IN2[i], 0);
  }
}

void setWheelSpeed(int wheel, int speed) {
  speed = (int)(speed * WHEEL_TRIM[wheel]);
  speed = constrain(speed, -PWM_MAX, PWM_MAX);
  if (WHEEL_INVERT[wheel]) speed = -speed;

  if (speed > 0) {
    ledcWrite(MOTOR_IN1[wheel], speed);
    ledcWrite(MOTOR_IN2[wheel], 0);
  } else if (speed < 0) {
    ledcWrite(MOTOR_IN1[wheel], 0);
    ledcWrite(MOTOR_IN2[wheel], -speed);
  } else {
    ledcWrite(MOTOR_IN1[wheel], 0);
    ledcWrite(MOTOR_IN2[wheel], 0);
  }
}

void setDriveSpeeds(int leftSpeed, int rightSpeed) {
  setWheelSpeed(0, leftSpeed);  // FL
  setWheelSpeed(2, leftSpeed);  // RL
  setWheelSpeed(1, rightSpeed); // FR
  setWheelSpeed(3, rightSpeed); // RR
}

void stopAllMotors() {
  for (int i = 0; i < 4; i++) {
    setWheelSpeed(i, 0);
  }
}
