#include "motion_demo.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp32-hal-rgb-led.h>
#include <math.h>

namespace {
constexpr int kImuSda = 48;
constexpr int kImuScl = 47;
constexpr uint8_t kRgbLedPin = 38;
constexpr auto kRgbLedOrder = LED_COLOR_ORDER_RGB;
constexpr uint8_t kWhoAmI = 0x00;
constexpr uint8_t kCtrl1 = 0x02;
constexpr uint8_t kCtrl2 = 0x03;
constexpr uint8_t kCtrl3 = 0x04;
constexpr uint8_t kCtrl7 = 0x08;
constexpr uint8_t kAccelXLow = 0x35;
constexpr float kAccelCountsPerG = 16384.0f;
constexpr float kGyroCountsPerDegreePerSecond = 128.0f;
constexpr unsigned kCalibrationSamples = 24;

struct Vector {
  float x;
  float y;
  float z;
};

uint8_t imuAddress;
unsigned calibrationSamples;
Vector gyroBias;
Vector calibrationGyro;
Vector calibrationAccel;
Vector up;
float heading;
uint32_t lastSampleUs;
uint32_t calibrationStartUs;
bool calibrationWarningLogged;

float dot(Vector a, Vector b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

float distanceSquared(Vector a, Vector b) {
  const Vector difference = {a.x - b.x, a.y - b.y, a.z - b.z};
  return dot(difference, difference);
}

bool readRegisters(uint8_t reg, uint8_t *data, size_t size) {
  Wire.beginTransmission(imuAddress);
  Wire.write(reg);
  // Match the board example: finish the register selection before reading.
  return Wire.endTransmission() == 0 &&
         Wire.requestFrom(imuAddress, size) == size &&
         Wire.readBytes(data, size) == size;
}

bool writeRegister(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(imuAddress);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

Vector readVector(const uint8_t *data, float scale) {
  const auto readAxis = [scale](const uint8_t *axis) {
    const uint16_t raw = axis[0] | (static_cast<uint16_t>(axis[1]) << 8);
    return static_cast<int16_t>(raw) / scale;
  };
  return {readAxis(data), readAxis(data + 2), readAxis(data + 4)};
}
}

bool MotionDemo::begin() {
  if (!Wire.begin(kImuSda, kImuScl, 400000)) {
    return false;
  }

  Wire.setTimeOut(10);
  for (const uint8_t address : {0x6b, 0x6a}) {
    imuAddress = address;
    uint8_t id = 0;
    uint8_t serialControl;
    if (readRegisters(kWhoAmI, &id, 1) && id == 0x05 &&
        writeRegister(kCtrl7, 0x00) &&
        readRegisters(kCtrl1, &serialControl, 1) &&
        writeRegister(kCtrl1, (serialControl | 0x40) & 0xfe) &&  // Auto-increment and oscillator.
        writeRegister(kCtrl2, 0x06) &&  // ±2 g, 125 Hz.
        writeRegister(kCtrl3, 0x46) &&  // ±256 degrees/s, 125 Hz.
        writeRegister(kCtrl7, 0x43)) {  // Board reference running mode for accel and gyro.
      calibrationSamples = 0;
      gyroBias = {};
      up = {};
      heading = 0.0f;
      lastSampleUs = micros();
      calibrationStartUs = lastSampleUs;
      calibrationWarningLogged = false;
      rgbLedWriteOrdered(kRgbLedPin, kRgbLedOrder, 80, 32, 0);  // Amber while calibrating.
      return true;
    }
  }

  Wire.end();
  return false;
}

void MotionDemo::clearStatusLed() {
  rgbLedWriteOrdered(kRgbLedPin, kRgbLedOrder, 0, 0, 0);
}

void MotionDemo::end() {
  clearStatusLed();
  writeRegister(kCtrl7, 0x00);
  Wire.end();
}

bool MotionDemo::update(uint32_t nowUs, uint32_t &headingCentiDegrees) {
  const bool calibrationOverdue = calibrationSamples < kCalibrationSamples &&
                                  nowUs - calibrationStartUs > 2000000 &&
                                  !calibrationWarningLogged;
  // The sensors update faster than the display. Read their latest outputs once per frame.
  uint8_t sample[12];
  if (!readRegisters(kAccelXLow, sample, sizeof(sample))) {
    if (calibrationOverdue) {
      Serial.println("Motion demo: IMU sample read failed");
      calibrationWarningLogged = true;
    }
    return false;
  }

  const uint32_t elapsedUs = nowUs - lastSampleUs;
  lastSampleUs = nowUs;
  const Vector accel = readVector(sample, kAccelCountsPerG);
  const Vector gyro = readVector(sample + 6, kGyroCountsPerDegreePerSecond);
  const float accelSquared = dot(accel, accel);
  const bool nearOneG = accelSquared >= 0.81f && accelSquared <= 1.21f;

  if (calibrationSamples < kCalibrationSamples) {
    if (calibrationSamples == 0) {
      calibrationGyro = gyro;
      calibrationAccel = accel;
    }
    // A stationary gyro can have a substantial offset. Check stability around
    // the first sample, then average the window to estimate that offset.
    if (!nearOneG || distanceSquared(gyro, calibrationGyro) > 4.0f ||
        distanceSquared(accel, calibrationAccel) > 0.04f * 0.04f) {
      if (calibrationOverdue) {
        Serial.println("Motion demo: waiting for steady gyro and accelerometer readings");
        calibrationWarningLogged = true;
      }
      calibrationSamples = 0;
      gyroBias = {};
      return false;
    }

    gyroBias.x += gyro.x / kCalibrationSamples;
    gyroBias.y += gyro.y / kCalibrationSamples;
    gyroBias.z += gyro.z / kCalibrationSamples;
    if (++calibrationSamples == kCalibrationSamples) {
      up = accel;
      rgbLedWriteOrdered(kRgbLedPin, kRgbLedOrder, 0, 80, 0);  // Green when motion input is ready.
      Serial.printf("Motion demo ready. Gyro zero: %.2f, %.2f, %.2f deg/s\n",
                    gyroBias.x, gyroBias.y, gyroBias.z);
    }
    return false;
  }

  if (nearOneG) {
    up.x += (accel.x - up.x) * 0.2f;
    up.y += (accel.y - up.y) * 0.2f;
    up.z += (accel.z - up.z) * 0.2f;
  }

  // Use the component around vertical so the board can be held upright or flat.
  const Vector unbiased = {gyro.x - gyroBias.x, gyro.y - gyroBias.y, gyro.z - gyroBias.z};
  const float clockwiseRate = -dot(unbiased, up) / sqrtf(dot(up, up));
  if (fabsf(clockwiseRate) < 0.5f || elapsedUs > 100000) {
    return false;
  }

  heading += clockwiseRate * (elapsedUs / 1000000.0f);
  if (heading < 0.0f) {
    heading += 360.0f;
  } else if (heading >= 360.0f) {
    heading -= 360.0f;
  }

  headingCentiDegrees = static_cast<uint32_t>(roundf(heading * 100.0f)) % 36000;
  return true;
}
