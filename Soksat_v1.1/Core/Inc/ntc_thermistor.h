#ifndef NTC_THERMISTOR_H
#define NTC_THERMISTOR_H

#include <stdint.h>
#include "stm32wlxx_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NTC_R_BALANCE_OHM      10000.0f
#define NTC_R25_OHM            10000.0f
#define NTC_BETA               3950.0f
#define NTC_ADC_MAX_COUNTS     4095.0f
#define NTC_FILTER_SAMPLES     16U
#define NTC_FILTER_TRIM        3U
#define NTC_SAMPLE_DELAY_MS    2U
#define NTC_ADC_TIMEOUT_MS     10U
#define NTC_STEINHART_A        0.0010217186f
#define NTC_STEINHART_B        0.0002451865f
#define NTC_STEINHART_C        0.0000000876741f
#define NTC_RAW_MIN_VALID      10U
#define NTC_RAW_MAX_VALID      4085U
#define NTC_TEMP_MIN_VALID     (-40.0f)
#define NTC_TEMP_MAX_VALID     125.0f

int32_t NTC_Init(void);
int32_t NTC_ReadFilteredADC(uint16_t *raw);
int32_t NTC_ConvertRawToCelsius(uint16_t raw, float *temperature_c);
int32_t NTC_ReadTemperatureCelsius(float *temperature_c);

#ifdef __cplusplus
}
#endif

#endif
