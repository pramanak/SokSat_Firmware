#pragma once

/**
 * Board pin map.
 *
 * ESP32-C3 Super Mini (demo):
 *   GPIO4  I2C SDA (MPU6050 + MLX90632)
 *   GPIO5  I2C SCL
 *   GPIO8  onboard LED, active low
 *
 * Classic ESP32 (older board):
 *   GPIO21 SDA, GPIO22 SCL, GPIO2 LED active high
 */
#if defined(CONFIG_IDF_TARGET_ESP32C3)
constexpr int kI2cSdaPin = 4;
constexpr int kI2cSclPin = 5;
constexpr int kLedPin = 8;
constexpr bool kLedActiveLow = true;
#else
constexpr int kI2cSdaPin = 21;
constexpr int kI2cSclPin = 22;
constexpr int kLedPin = 2;
constexpr bool kLedActiveLow = false;
#endif
