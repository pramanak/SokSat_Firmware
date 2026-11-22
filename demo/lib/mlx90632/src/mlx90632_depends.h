/**
 * @file mlx90632_depends.h
 * @brief Platform hooks required by the Melexis MLX90632 library.
 *
 *  Created on: Nov 2, 2026
 *      Author: ASUS
 */

#ifndef MLX90632_DEPENDS_H
#define MLX90632_DEPENDS_H

#include <stdint.h>

/** Read one 16-bit register (big-endian on the wire). Returns 0 or a negative errno. */
int32_t mlx90632_i2c_read(int16_t register_address, uint16_t *value);

/** Write one 16-bit register. Returns 0 or a negative errno. */
int32_t mlx90632_i2c_write(int16_t register_address, uint16_t value);

/** Delay used by the library. Only min_range (microseconds) is honoured. */
void mlx90632_sleep_us(int min_range, int max_range);

/** Delay in milliseconds. */
void mlx90632_sleep_ms(int msecs);

/**
 * Optional bus-lock hooks. The application can install a mutex so a complete
 * register transaction stays atomic when another task shares the I2C bus.
 */
typedef void (*mlx90632_bus_lock_fn)(void);
void mlx90632_set_bus_lock(mlx90632_bus_lock_fn lock_fn,
                           mlx90632_bus_lock_fn unlock_fn);

#endif /* MLX90632_DEPENDS_H */
