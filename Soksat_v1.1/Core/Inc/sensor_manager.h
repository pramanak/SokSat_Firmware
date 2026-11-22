/*
 * sensor_manager.h
 *
 *  Created on: Nov 2, 2026
 *      Author: ASUS
 */


#ifndef SENSOR_MANAGER_H
#define SENSOR_MANAGER_H

#include <stdint.h>

int32_t SensorManager_Init(void);

int32_t SensorManager_ReadRaw(
    int16_t *ambient_new,
    int16_t *ambient_old,
    int16_t *object_new,
    int16_t *object_old
);

int32_t SensorManager_ReadTemperature(
    double *ambient_celsius,
    double *object_celsius
);

#endif
