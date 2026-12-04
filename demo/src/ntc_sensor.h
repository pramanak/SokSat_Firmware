#pragma once

#include <stdint.h>

/**
 * 10k NTC thermistor on the ESP32-S3 ADC.
 *
 * Divider: 3V3 -- 10k -- ADC node -- NTC -- GND, with 100 nF from the ADC
 * node to GND. The calibration matches the production STM32 collar
 * (ntc_thermistor.c): R25 = 10k, Beta = 3950 and the same Steinhart-Hart
 * coefficients.
 */
class NtcSensor {
public:
    /** Configure the ADC pin. */
    bool begin();

    /** Read one filtered temperature in degrees Celsius. */
    bool read(float &celsius);

    /** Human-readable reason for the last failure, or nullptr. */
    const char *lastError() const { return last_error_; }

    /** ADC node voltage from the last read, in millivolts. */
    float lastMillivolts() const { return last_mv_; }

private:
    bool readFilteredMillivolts(float &millivolts);
    const char *last_error_ = "not started";
    float last_mv_ = 0.0f;
};
