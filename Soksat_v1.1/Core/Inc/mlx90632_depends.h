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
void usleep(int min_range, int max_range);

/** Delay in milliseconds. */
void msleep(int msecs);

#endif /* MLX90632_DEPENDS_H */
