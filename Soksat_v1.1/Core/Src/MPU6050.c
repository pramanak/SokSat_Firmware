/**
 * @file imu.c
 * @brief MPU6050 accelerometer driver (I2C2).
 */

#include "main.h"
#include "MPU6050.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

extern I2C_HandleTypeDef hi2c2;

/* AD0 low = 0x68, AD0 high = 0x69. HAL expects the 7-bit address shifted left. */
#define IMU_I2C_ADDR_7BIT   0x68U
#define IMU_I2C_ADDRESS     (IMU_I2C_ADDR_7BIT << 1)
#define IMU_I2C_TIMEOUT_MS  100U

#define REG_SMPLRT_DIV      0x19U
#define REG_CONFIG          0x1AU
#define REG_GYRO_CONFIG     0x1BU
#define REG_ACCEL_CONFIG    0x1CU
#define REG_ACCEL_XOUT_H    0x3BU
#define REG_PWR_MGMT_1      0x6BU
#define REG_WHO_AM_I        0x75U

#define WHO_AM_I_VALUE      0x68U
#define PWR_DEVICE_RESET    0x80U
#define PWR_CLKSEL_PLL_X    0x01U   /* wake up, gyro X PLL clock */

#define CFG_DLPF_44HZ       0x03U   /* gyro output rate becomes 1 kHz */
#define SMPLRT_DIV_100HZ    9U      /* 1 kHz / (1 + 9) = 100 Hz */
#define GYRO_FS_250DPS      (0U << 3)
#define ACCEL_FS_2G         (0U << 3)

static int32_t write_reg(uint8_t reg, uint8_t value)
{
    if (HAL_I2C_Mem_Write(&hi2c2, IMU_I2C_ADDRESS, reg, I2C_MEMADD_SIZE_8BIT,
                          &value, 1U, IMU_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return -EIO;
    }
    return 0;
}

static int32_t read_regs(uint8_t reg, uint8_t *data, uint16_t length)
{
    if (HAL_I2C_Mem_Read(&hi2c2, IMU_I2C_ADDRESS, reg, I2C_MEMADD_SIZE_8BIT,
                         data, length, IMU_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return -EIO;
    }
    return 0;
}

int32_t Imu_ReadId(uint8_t *id)
{
    if (id == NULL)
    {
        return -EINVAL;
    }
    return read_regs(REG_WHO_AM_I, id, 1U);
}

int32_t Imu_Init(void)
{
    uint8_t id = 0U;
    int32_t status = Imu_ReadId(&id);

    if (status < 0)
    {
        return status;
    }
    if (id != WHO_AM_I_VALUE)
    {
        return -ENODEV;
    }

    status = write_reg(REG_PWR_MGMT_1, PWR_DEVICE_RESET);
    if (status < 0)
    {
        return status;
    }
    HAL_Delay(100U);                                   /* reset takes ~100 ms */

    status = write_reg(REG_PWR_MGMT_1, PWR_CLKSEL_PLL_X);
    if (status < 0)
    {
        return status;
    }
    HAL_Delay(10U);

    status = write_reg(REG_CONFIG, CFG_DLPF_44HZ);
    if (status < 0)
    {
        return status;
    }

    status = write_reg(REG_SMPLRT_DIV, SMPLRT_DIV_100HZ);
    if (status < 0)
    {
        return status;
    }

    status = write_reg(REG_GYRO_CONFIG, GYRO_FS_250DPS);
    if (status < 0)
    {
        return status;
    }

    return write_reg(REG_ACCEL_CONFIG, ACCEL_FS_2G);
}

int32_t Imu_ReadAccelRaw(int16_t *x, int16_t *y, int16_t *z)
{
    uint8_t raw[6];
    int32_t status;

    if ((x == NULL) || (y == NULL) || (z == NULL))
    {
        return -EINVAL;
    }

    /* One burst read keeps X, Y and Z from the same sample. */
    status = read_regs(REG_ACCEL_XOUT_H, raw, sizeof(raw));
    if (status < 0)
    {
        return status;
    }

    *x = (int16_t)(((uint16_t)raw[0] << 8) | raw[1]);
    *y = (int16_t)(((uint16_t)raw[2] << 8) | raw[3]);
    *z = (int16_t)(((uint16_t)raw[4] << 8) | raw[5]);
    return 0;
}

int32_t Imu_ReadMotionRaw(int16_t *ax, int16_t *ay, int16_t *az,
                          int16_t *gx, int16_t *gy, int16_t *gz)
{
    uint8_t raw[14];
    int32_t status;

    if ((ax == NULL) || (ay == NULL) || (az == NULL) ||
        (gx == NULL) || (gy == NULL) || (gz == NULL))
    {
        return -EINVAL;
    }

    /* 0x3B..0x48: accel X/Y/Z, temperature, gyro X/Y/Z. One transaction
     * so every axis belongs to the same internal conversion. */
    status = read_regs(REG_ACCEL_XOUT_H, raw, sizeof(raw));
    if (status < 0)
    {
        return status;
    }

    *ax = (int16_t)(((uint16_t)raw[0] << 8) | raw[1]);
    *ay = (int16_t)(((uint16_t)raw[2] << 8) | raw[3]);
    *az = (int16_t)(((uint16_t)raw[4] << 8) | raw[5]);

    /* raw[6..7] is the die temperature, not part of the motion frame. */
    *gx = (int16_t)(((uint16_t)raw[8] << 8) | raw[9]);
    *gy = (int16_t)(((uint16_t)raw[10] << 8) | raw[11]);
    *gz = (int16_t)(((uint16_t)raw[12] << 8) | raw[13]);
    return 0;
}
