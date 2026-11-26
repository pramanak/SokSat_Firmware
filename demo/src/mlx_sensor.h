#pragma once

#include <stdint.h>

/**
 * MLX90632 ambient/object temperature sensor.
 *
 * Port of the STM32 collar's sensor_manager.c: loads the factory calibration
 * from the sensor EEPROM once, then converts each raw measurement pair to
 * Celsius.
 */
class MlxSensor {
public:
    /** Initialise the sensor and load its factory calibration. */
    bool begin();

    /** Read one ambient/object pair in degrees Celsius. */
    bool read(float &ambient_c, float &object_c);

    /** Human-readable reason for the last failure, or nullptr. */
    const char *lastError() const { return last_error_; }

private:
    bool loadCalibration();
    bool readCalS16(uint16_t address, int16_t &value);
    bool readCalS32(uint16_t address, int32_t &value);

    struct Calibration {
        int32_t P_R = 0;
        int32_t P_G = 0;
        int32_t P_T = 0;
        int32_t P_O = 0;
        int32_t Ea = 0;
        int32_t Eb = 0;
        int32_t Fa = 0;
        int32_t Fb = 0;
        int32_t Ga = 0;
        int16_t Gb = 0;
        int16_t Ka = 0;
        int16_t Ha = 0;
        int16_t Hb = 0;
    };

    Calibration calibration_;
    bool calibrated_ = false;
    const char *last_error_ = "not started";
};
