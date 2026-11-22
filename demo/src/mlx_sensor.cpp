#include "mlx_sensor.h"

#include <Arduino.h>
#include <errno.h>
#include <math.h>

extern "C" {
#include "mlx90632.h"
#include "mlx90632_depends.h"
}

namespace {

/* Plausibility limits, identical to the STM32 collar's sensor_manager.c. */
constexpr float kAmbientMinC = -40.0f;
constexpr float kAmbientMaxC = 125.0f;
constexpr float kObjectMinC = -40.0f;
constexpr float kObjectMaxC = 300.0f;

}  // namespace

bool MlxSensor::readCalS16(uint16_t address, int16_t &value) {
    uint16_t word = 0;
    if (mlx90632_i2c_read((int16_t)address, &word) < 0) {
        return false;
    }
    value = (int16_t)word;
    return true;
}

bool MlxSensor::readCalS32(uint16_t address, int32_t &value) {
    uint16_t low = 0;
    uint16_t high = 0;
    if (mlx90632_i2c_read((int16_t)address, &low) < 0) {
        return false;
    }
    if (mlx90632_i2c_read((int16_t)(address + 1U), &high) < 0) {
        return false;
    }
    value = (int32_t)(((uint32_t)high << 16) | low);
    return true;
}

bool MlxSensor::loadCalibration() {
    Calibration &cal = calibration_;

    if (!readCalS32(MLX90632_EE_P_R, cal.P_R)) return false;
    if (!readCalS32(MLX90632_EE_P_G, cal.P_G)) return false;
    if (!readCalS32(MLX90632_EE_P_T, cal.P_T)) return false;
    if (!readCalS32(MLX90632_EE_P_O, cal.P_O)) return false;
    if (!readCalS32(MLX90632_EE_Ea, cal.Ea)) return false;
    if (!readCalS32(MLX90632_EE_Eb, cal.Eb)) return false;
    if (!readCalS32(MLX90632_EE_Fa, cal.Fa)) return false;
    if (!readCalS32(MLX90632_EE_Fb, cal.Fb)) return false;
    if (!readCalS32(MLX90632_EE_Ga, cal.Ga)) return false;
    if (!readCalS16(MLX90632_EE_Gb, cal.Gb)) return false;
    if (!readCalS16(MLX90632_EE_Ka, cal.Ka)) return false;
    if (!readCalS16(MLX90632_EE_Ha, cal.Ha)) return false;
    if (!readCalS16(MLX90632_EE_Hb, cal.Hb)) return false;

    /* These are used as divisors; zero means the EEPROM read is bad. */
    if (cal.P_G == 0 || cal.Ea == 0 || cal.Fa == 0 || cal.Ha == 0) {
        return false;
    }

    calibrated_ = true;
    return true;
}

bool MlxSensor::begin() {
    calibrated_ = false;
    const int status = mlx90632_init();

    /* ERANGE means the sensor supports extended range: not an error. */
    if (status != 0 && status != ERANGE) {
        last_error_ = "MLX90632 init failed";
        return false;
    }

    if (!loadCalibration()) {
        last_error_ = "calibration read failed";
        return false;
    }

    last_error_ = nullptr;
    return true;
}

bool MlxSensor::read(float &ambient_c, float &object_c) {
    if (!calibrated_) {
        last_error_ = "not calibrated";
        return false;
    }

    int16_t ambient_new = 0;
    int16_t ambient_old = 0;
    int16_t object_new = 0;
    int16_t object_old = 0;

    if (mlx90632_read_temp_raw(&ambient_new, &ambient_old, &object_new, &object_old) < 0) {
        last_error_ = "read failed";
        return false;
    }

    const Calibration &cal = calibration_;
    const double pre_ambient =
        mlx90632_preprocess_temp_ambient(ambient_new, ambient_old, cal.Gb);
    const double pre_object = mlx90632_preprocess_temp_object(
        object_new, object_old, ambient_new, ambient_old, cal.Ka);

    const double ambient = mlx90632_calc_temp_ambient(
        ambient_new, ambient_old, cal.P_T, cal.P_R, cal.P_G, cal.P_O, cal.Gb);
    const double object = mlx90632_calc_temp_object(
        (int32_t)pre_object, (int32_t)pre_ambient, cal.Ea, cal.Eb, cal.Ga, cal.Fa,
        cal.Fb, cal.Ha, cal.Hb);

    if (!isfinite(ambient) || !isfinite(object) ||
        ambient < kAmbientMinC || ambient > kAmbientMaxC ||
        object < kObjectMinC || object > kObjectMaxC) {
        last_error_ = "reading out of range";
        return false;
    }

    ambient_c = (float)ambient;
    object_c = (float)object;
    last_error_ = nullptr;
    return true;
}
