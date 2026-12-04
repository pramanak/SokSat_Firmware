#include "ntc_sensor.h"

#include <Arduino.h>
#include <math.h>

#include "board.h"

namespace {

// Divider: 3V3 -- 10k -- ADC node -- NTC -- GND.
constexpr uint8_t kFilterSamples = 16;
constexpr uint8_t kFilterTrim = 3;
constexpr uint32_t kSampleDelayMs = 2;
constexpr float kSeriesOhm = 10000.0f;
constexpr float kSupplyMv = 3300.0f;

// 10k NTC, Beta 3950. Coefficients from the production ntc_thermistor.c.
constexpr float kSteinhartA = 0.0010217186f;
constexpr float kSteinhartB = 0.0002451865f;
constexpr float kSteinhartC = 0.0000000876741f;

// The valid raw-count window (10..4085 of 4095) expressed in millivolts.
constexpr float kMinValidMv = 8.0f;
constexpr float kMaxValidMv = 3292.0f;
constexpr float kTempMinC = -40.0f;
constexpr float kTempMaxC = 125.0f;

void sortSamples(float *samples, uint8_t count) {
    for (uint8_t i = 1; i < count; ++i) {
        const float value = samples[i];
        uint8_t j = i;
        while (j > 0 && samples[j - 1] > value) {
            samples[j] = samples[j - 1];
            --j;
        }
        samples[j] = value;
    }
}

}  // namespace

bool NtcSensor::begin() {
    pinMode(kNtcPin, INPUT);
    analogReadResolution(12);
    analogSetPinAttenuation(kNtcPin, ADC_11db);
    last_error_ = nullptr;
    return true;
}

bool NtcSensor::readFilteredMillivolts(float &millivolts) {
    float samples[kFilterSamples];
    uint8_t valid = 0;

    for (uint8_t i = 0; i < kFilterSamples; ++i) {
        const uint32_t mv = analogReadMilliVolts(kNtcPin);
        if (mv > 0) {
            samples[valid++] = static_cast<float>(mv);
        }
        delay(kSampleDelayMs);
    }

    if (valid <= (2U * kFilterTrim)) {
        last_error_ = "not enough samples";
        return false;
    }

    sortSamples(samples, valid);

    const uint8_t first = kFilterTrim;
    const uint8_t last = static_cast<uint8_t>(valid - kFilterTrim);
    float sum = 0.0f;
    for (uint8_t i = first; i < last; ++i) {
        sum += samples[i];
    }
    const float average = sum / static_cast<float>(last - first);

    if (average < kMinValidMv || average > kMaxValidMv) {
        last_error_ = "adc out of range";
        return false;
    }

    millivolts = average;
    return true;
}

bool NtcSensor::read(float &celsius) {
    float mv = 0.0f;
    last_mv_ = 0.0f;
    if (!readFilteredMillivolts(mv)) {
        return false;
    }
    last_mv_ = mv;

    const float r_ntc = kSeriesOhm * (mv / (kSupplyMv - mv));
    if (!(r_ntc > 0.0f)) {
        last_error_ = "invalid resistance";
        return false;
    }

    const float log_r = logf(r_ntc);
    const float inv_k = kSteinhartA + (kSteinhartB * log_r) +
                        (kSteinhartC * log_r * log_r * log_r);
    if (!(inv_k > 0.0f)) {
        last_error_ = "invalid thermistor curve";
        return false;
    }

    const float temp_c = (1.0f / inv_k) - 273.15f;
    if (!isfinite(temp_c) || temp_c < kTempMinC || temp_c > kTempMaxC) {
        last_error_ = "temperature out of range";
        return false;
    }

    celsius = temp_c;
    last_error_ = nullptr;
    return true;
}
