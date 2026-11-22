/**
 * @file MPU6050.h
 * @brief MPU6050 accelerometer driver (I2C2).
 */

#ifndef MPU6050_H
#define MPU6050_H

#include <stdint.h>

/**
 * Reset and configure the MPU6050: accel +/-2 g, gyro +/-250 dps,
 * 44 Hz low-pass filter, 100 Hz sample rate.
 * @retval 0        success
 * @retval -EIO     I2C failure
 * @retval -ENODEV  WHO_AM_I did not match an MPU6050
 */
int32_t Imu_Init(void);

/** Read the WHO_AM_I register (0x68 on a genuine MPU6050). */
int32_t Imu_ReadId(uint8_t *id);

/** Read raw accelerometer counts. At +/-2 g, 16384 counts = 1 g. */
int32_t Imu_ReadAccelRaw(int16_t *x, int16_t *y, int16_t *z);

/**
 * @brief Read one accelerometer + gyroscope sample in a single burst.
 *
 * Reading 0x3B..0x48 in one I2C transaction keeps all six axes from the
 * same internal sample, which matters for the batched motion frame where
 * rows must be consecutive in time.
 *
 * Accelerometer counts are 16384 per g (+/-2 g full scale); gyroscope
 * counts are 131 per degree/second (+/-250 dps full scale).
 *
 * @return 0 on success, -EINVAL on a null pointer, -EIO on I2C failure
 */
int32_t Imu_ReadMotionRaw(int16_t *ax, int16_t *ay, int16_t *az,
                          int16_t *gx, int16_t *gy, int16_t *gz);

#endif /* MPU6050_H */
