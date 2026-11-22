#include "ntc_thermistor.h"

#include "main.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>

extern ADC_HandleTypeDef hadc;

static void sort_samples(uint16_t *samples, uint16_t count)
{
    uint16_t i;
    uint16_t j;

    for (i = 1U; i < count; i++)
    {
        const uint16_t value = samples[i];
        j = i;

        while ((j > 0U) && (samples[j - 1U] > value))
        {
            samples[j] = samples[j - 1U];
            j--;
        }
        samples[j] = value;
    }
}

int32_t NTC_Init(void)
{
    return 0;
}

int32_t NTC_ReadFilteredADC(uint16_t *raw)
{
    ADC_ChannelConfTypeDef sConfig = {0};
    uint16_t samples[NTC_FILTER_SAMPLES];
    uint16_t valid = 0U;

    if (raw == NULL)
    {
        return -EINVAL;
    }

    MX_ADC_Init();

    if (HAL_ADCEx_Calibration_Start(&hadc) != HAL_OK)
    {
        (void)HAL_ADC_DeInit(&hadc);
        return -EIO;
    }

    sConfig.Channel = ADC_CHANNEL_2;
    sConfig.Rank = ADC_REGULAR_RANK_1;
    sConfig.SamplingTime = ADC_SAMPLETIME_160CYCLES_5;
    if (HAL_ADC_ConfigChannel(&hadc, &sConfig) != HAL_OK)
    {
        (void)HAL_ADC_DeInit(&hadc);
        return -EIO;
    }

    for (uint16_t i = 0U; i < NTC_FILTER_SAMPLES; i++)
    {
        if (HAL_ADC_Start(&hadc) != HAL_OK)
        {
            continue;
        }

        if (HAL_ADC_PollForConversion(&hadc, NTC_ADC_TIMEOUT_MS) == HAL_OK)
        {
            samples[valid++] = (uint16_t)HAL_ADC_GetValue(&hadc);
        }

        (void)HAL_ADC_Stop(&hadc);
        HAL_Delay(NTC_SAMPLE_DELAY_MS);
    }

    (void)HAL_ADC_DeInit(&hadc);

    if (valid <= (2U * NTC_FILTER_TRIM))
    {
        return -EIO;
    }

    sort_samples(samples, valid);

    const uint16_t first = NTC_FILTER_TRIM;
    const uint16_t last = (uint16_t)(valid - NTC_FILTER_TRIM);
    uint32_t sum = 0U;

    for (uint16_t i = first; i < last; i++)
    {
        sum += samples[i];
    }

    *raw = (uint16_t)((sum + (uint32_t)((last - first) / 2U)) / (uint32_t)(last - first));
    return 0;
}

int32_t NTC_ConvertRawToCelsius(uint16_t raw, float *temperature_c)
{
    if (temperature_c == NULL)
    {
        return -EINVAL;
    }

    if ((raw < NTC_RAW_MIN_VALID) || (raw > NTC_RAW_MAX_VALID))
    {
        return -ENODATA;
    }

    const float r_ntc = NTC_R_BALANCE_OHM *
                        ((float)raw / (NTC_ADC_MAX_COUNTS - (float)raw));
    const float log_r = logf(r_ntc);
    const float inv_k = NTC_STEINHART_A +
                        (NTC_STEINHART_B * log_r) +
                        (NTC_STEINHART_C * log_r * log_r * log_r);
    const float temp_c = (1.0f / inv_k) - 273.15f;

    if ((isfinite(temp_c) == 0) ||
        (temp_c < NTC_TEMP_MIN_VALID) ||
        (temp_c > NTC_TEMP_MAX_VALID))
    {
        return -ERANGE;
    }

    *temperature_c = temp_c;
    return 0;
}

int32_t NTC_ReadTemperatureCelsius(float *temperature_c)
{
    uint16_t raw = 0U;

    if (temperature_c == NULL)
    {
        return -EINVAL;
    }

    const int32_t read_status = NTC_ReadFilteredADC(&raw);
    if (read_status != 0)
    {
        return read_status;
    }

    return NTC_ConvertRawToCelsius(raw, temperature_c);
}
