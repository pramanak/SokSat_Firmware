#pragma once

/**
 * Board pin map for the Waveshare ESP32-S3-Zero.
 *
 *   GPIO8  I2C SDA (MPU6050)
 *   GPIO9  I2C SCL
 *   GPIO1  NTC divider (ADC1_CH0)
 *   GPIO21 onboard WS2812 RGB LED
 *
 * Avoid the strapping pins (GPIO0, 3, 45, 46), native USB (GPIO19/20),
 * UART0 (GPIO43/44) and the PSRAM pins (GPIO33-37).
 */
constexpr int kI2cSdaPin = 8;
constexpr int kI2cSclPin = 9;
constexpr int kNtcPin = 1;
constexpr int kLedPin = 21;
