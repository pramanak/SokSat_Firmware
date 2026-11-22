/**
 * @file mlx90632_depends.c
 * @brief STM32 HAL I2C and timing functions that connect the MLX90632
 *        library to the MCU.
 *
 *  Created on: Nov 2, 2026
 *      Author: ASUS
 */

#include "main.h"
#include "mlx90632_depends.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

extern I2C_HandleTypeDef hi2c2;

#define MLX90632_I2C_ADDRESS     (0x3AU << 1)
#define MLX90632_I2C_TIMEOUT_MS  100U

/* Busy-wait for short delays using the Cortex-M DWT cycle counter. */
static void delay_us(uint32_t us)
{
    static uint8_t dwt_ready = 0U;

    if (dwt_ready == 0U)
    {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0U;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        dwt_ready = 1U;
    }

    const uint32_t cycles = us * (SystemCoreClock / 1000000U);
    const uint32_t start = DWT->CYCCNT;

    while ((uint32_t)(DWT->CYCCNT - start) < cycles)
    {
    }
}

int32_t mlx90632_i2c_read(int16_t register_address, uint16_t *value)
{
    uint8_t rx[2];

    if (value == NULL)
    {
        return -EINVAL;
    }

    if (HAL_I2C_Mem_Read(&hi2c2, MLX90632_I2C_ADDRESS,
                         (uint16_t)register_address, I2C_MEMADD_SIZE_16BIT,
                         rx, sizeof(rx), MLX90632_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return -EIO;
    }

    *value = (uint16_t)(((uint16_t)rx[0] << 8) | rx[1]);
    return 0;
}

int32_t mlx90632_i2c_write(int16_t register_address, uint16_t value)
{
    uint8_t tx[2];

    tx[0] = (uint8_t)(value >> 8);
    tx[1] = (uint8_t)(value & 0xFFU);

    if (HAL_I2C_Mem_Write(&hi2c2, MLX90632_I2C_ADDRESS,
                          (uint16_t)register_address, I2C_MEMADD_SIZE_16BIT,
                          tx, sizeof(tx), MLX90632_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return -EIO;
    }

    return 0;
}

void usleep(int min_range, int max_range)
{
    (void)max_range;

    if (min_range <= 0)
    {
        return;
    }

    if (min_range >= 1000)
    {
        /* Long waits (the library polls in 10 ms steps): let the tick do it. */
        HAL_Delay(((uint32_t)min_range + 999U) / 1000U);
    }
    else
    {
        delay_us((uint32_t)min_range);
    }
}

void msleep(int msecs)
{
    if (msecs > 0)
    {
        HAL_Delay((uint32_t)msecs);
    }
}
