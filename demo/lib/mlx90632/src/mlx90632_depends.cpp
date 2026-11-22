/*
 * mlx90632_depends.cpp
 *
 * ESP32/Arduino Wire shim for the Melexis MLX90632 library.
 * Ported from the STM32 HAL version in the original collar firmware.
 *
 * Compiled as C++ because the Arduino core is C++, but the definitions keep
 * C linkage so the C driver (mlx90632.c) can call them.
 */

#include <Arduino.h>
#include <Wire.h>

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

extern "C" {

#include "mlx90632_depends.h"

/* 7-bit I2C address; Wire adds the read/write bit. */
#define MLX90632_I2C_ADDRESS 0x3AU

static mlx90632_bus_lock_fn g_bus_lock = nullptr;
static mlx90632_bus_lock_fn g_bus_unlock = nullptr;

class BusGuard {
public:
    BusGuard() {
        if (g_bus_lock != nullptr) {
            g_bus_lock();
        }
    }
    ~BusGuard() {
        if (g_bus_unlock != nullptr) {
            g_bus_unlock();
        }
    }
};

static void write_register_address(int16_t register_address)
{
    Wire.write((uint8_t)(((uint16_t)register_address >> 8) & 0xFFU));
    Wire.write((uint8_t)((uint16_t)register_address & 0xFFU));
}

void mlx90632_set_bus_lock(mlx90632_bus_lock_fn lock_fn,
                           mlx90632_bus_lock_fn unlock_fn)
{
    g_bus_lock = lock_fn;
    g_bus_unlock = unlock_fn;
}

int32_t mlx90632_i2c_read(int16_t register_address, uint16_t *value)
{
    if (value == NULL)
    {
        return -EINVAL;
    }

    BusGuard guard;

    Wire.beginTransmission(MLX90632_I2C_ADDRESS);
    write_register_address(register_address);
    if (Wire.endTransmission(false) != 0)
    {
        return -EIO;
    }

    if (Wire.requestFrom((uint8_t)MLX90632_I2C_ADDRESS, (uint8_t)2) != 2)
    {
        return -EIO;
    }

    const uint8_t high = (uint8_t)Wire.read();
    const uint8_t low = (uint8_t)Wire.read();
    *value = (uint16_t)(((uint16_t)high << 8) | low);
    return 0;
}

int32_t mlx90632_i2c_write(int16_t register_address, uint16_t value)
{
    BusGuard guard;

    Wire.beginTransmission(MLX90632_I2C_ADDRESS);
    write_register_address(register_address);
    Wire.write((uint8_t)((value >> 8) & 0xFFU));
    Wire.write((uint8_t)(value & 0xFFU));
    if (Wire.endTransmission() != 0)
    {
        return -EIO;
    }
    return 0;
}

void mlx90632_sleep_us(int min_range, int max_range)
{
    (void)max_range;

    if (min_range <= 0)
    {
        return;
    }

    if (min_range >= 1000)
    {
        delay((uint32_t)((min_range + 999) / 1000));
    }
    else
    {
        delayMicroseconds((uint32_t)min_range);
    }
}

void mlx90632_sleep_ms(int msecs)
{
    if (msecs > 0)
    {
        delay((uint32_t)msecs);
    }
}

}  // extern "C"
