/**
 * @file sensor_manager.c
 * @brief Coordinates MLX90632 initialization, calibration and temperature readings.
 *
 *  Created on: Nov 2, 2026
 *      Author: ASUS
 */

#include "sensor_manager.h"
#include "mlx90632.h"
#include "mlx90632_depends.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>

/* Plausibility limits (degrees Celsius) used to reject invalid results. */
#define AMBIENT_MIN_C  (-40.0)
#define AMBIENT_MAX_C  (125.0)
#define OBJECT_MIN_C   (-40.0)
#define OBJECT_MAX_C   (300.0)

/* Factory calibration coefficients, loaded once from the sensor EEPROM. */
typedef struct
{
    int32_t P_R, P_G, P_T, P_O;
    int32_t Ea, Eb, Fa, Fb, Ga;
    int16_t Gb, Ka, Ha, Hb;
} mlx_calibration_t;

static mlx_calibration_t cal;
static uint8_t cal_loaded = 0U;

static int32_t read_cal_s16(uint16_t address, int16_t *value)
{
    uint16_t word = 0U;
    const int32_t status = mlx90632_i2c_read((int16_t)address, &word);

    if (status < 0)
    {
        return status;
    }

    *value = (int16_t)word;
    return 0;
}

/* 32-bit coefficients: low word at `address`, high word at `address + 1`. */
static int32_t read_cal_s32(uint16_t address, int32_t *value)
{
    uint16_t low = 0U;
    uint16_t high = 0U;
    int32_t status = mlx90632_i2c_read((int16_t)address, &low);

    if (status < 0)
    {
        return status;
    }

    status = mlx90632_i2c_read((int16_t)(address + 1U), &high);
    if (status < 0)
    {
        return status;
    }

    *value = (int32_t)(((uint32_t)high << 16) | low);
    return 0;
}

static int32_t load_calibration(void)
{
    int32_t status;

#define READ_S32(addr, field)                       \
    do {                                            \
        status = read_cal_s32((addr), &cal.field);  \
        if (status < 0) { return status; }          \
    } while (0)

#define READ_S16(addr, field)                       \
    do {                                            \
        status = read_cal_s16((addr), &cal.field);  \
        if (status < 0) { return status; }          \
    } while (0)

    READ_S32(MLX90632_EE_P_R, P_R);
    READ_S32(MLX90632_EE_P_G, P_G);
    READ_S32(MLX90632_EE_P_T, P_T);
    READ_S32(MLX90632_EE_P_O, P_O);
    READ_S32(MLX90632_EE_Ea,  Ea);
    READ_S32(MLX90632_EE_Eb,  Eb);
    READ_S32(MLX90632_EE_Fa,  Fa);
    READ_S32(MLX90632_EE_Fb,  Fb);
    READ_S32(MLX90632_EE_Ga,  Ga);
    READ_S16(MLX90632_EE_Gb,  Gb);
    READ_S16(MLX90632_EE_Ka,  Ka);
    READ_S16(MLX90632_EE_Ha,  Ha);
    READ_S16(MLX90632_EE_Hb,  Hb);

#undef READ_S32
#undef READ_S16

    /* These are used as divisors; zero means the EEPROM read is bad. */
    if ((cal.P_G == 0) || (cal.Ea == 0) || (cal.Fa == 0) || (cal.Ha == 0))
    {
        return -EINVAL;
    }

    cal_loaded = 1U;
    return 0;
}

int32_t SensorManager_Init(void)
{
    const int32_t status = mlx90632_init();

    /* The library returns ERANGE when extended-range is supported: not an error. */
    if ((status != 0) && (status != ERANGE))
    {
        return status;
    }

    return load_calibration();
}

int32_t SensorManager_ReadRaw(
    int16_t *ambient_new,
    int16_t *ambient_old,
    int16_t *object_new,
    int16_t *object_old)
{
    if ((ambient_new == NULL) || (ambient_old == NULL) ||
        (object_new == NULL) || (object_old == NULL))
    {
        return -EINVAL;
    }

    return mlx90632_read_temp_raw(ambient_new, ambient_old,
                                  object_new, object_old);
}

int32_t SensorManager_ReadTemperature(
    double *ambient_celsius,
    double *object_celsius)
{
    int16_t ambient_new, ambient_old, object_new, object_old;
    int32_t status;

    if ((ambient_celsius == NULL) || (object_celsius == NULL))
    {
        return -EINVAL;
    }

    if (cal_loaded == 0U)
    {
        return -EAGAIN;
    }

    status = SensorManager_ReadRaw(&ambient_new, &ambient_old,
                                   &object_new, &object_old);
    if (status < 0)
    {
        return status;
    }

    const double pre_ambient = mlx90632_preprocess_temp_ambient(
        ambient_new, ambient_old, cal.Gb);

    const double pre_object = mlx90632_preprocess_temp_object(
        object_new, object_old, ambient_new, ambient_old, cal.Ka);

    const double ambient = mlx90632_calc_temp_ambient(
        ambient_new, ambient_old,
        cal.P_T, cal.P_R, cal.P_G, cal.P_O, cal.Gb);

    /* The library API takes the preprocessed values as int32_t. */
    const double object = mlx90632_calc_temp_object(
        (int32_t)pre_object, (int32_t)pre_ambient,
        cal.Ea, cal.Eb, cal.Ga, cal.Fa, cal.Fb, cal.Ha, cal.Hb);

    if ((isfinite(ambient) == 0) || (isfinite(object) == 0) ||
        (ambient < AMBIENT_MIN_C) || (ambient > AMBIENT_MAX_C) ||
        (object < OBJECT_MIN_C) || (object > OBJECT_MAX_C))
    {
        return -EDOM;
    }

    *ambient_celsius = ambient;
    *object_celsius = object;
    return 0;
}
