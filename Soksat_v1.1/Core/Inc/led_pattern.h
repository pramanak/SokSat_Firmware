/*
 * led_pattern.h
 *
 * Blink pattern for the collar status LED: N flashes of 100 ms on and
 * 150 ms off, driven from the main loop so no timer ISR is needed.
 *
 * Pure state, host-testable; the GPIO glue lives in led.c.
 */

#ifndef LED_PATTERN_H
#define LED_PATTERN_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** On-time of one flash, milliseconds. */
#define LED_PATTERN_ON_MS      100u

/** Gap between flashes, milliseconds. */
#define LED_PATTERN_OFF_MS     150u

/** Largest accepted flash count. */
#define LED_PATTERN_MAX_FLASHES 10u

/**
 * @brief Duration of a whole pattern, milliseconds.
 *
 * @param[in] flashes  flash count; 0 returns 0
 */
uint32_t LedPattern_DurationMs(uint8_t flashes);

typedef struct
{
  uint8_t  total;       /**< flashes requested            */
  uint8_t  done;        /**< flashes completed            */
  bool     active;
  bool     on;
  uint32_t phase_start; /**< tick when the current phase began */
} led_pattern_t;

/** @brief Reset to idle and off. */
void LedPattern_Init(led_pattern_t *p);

/**
 * @brief Start a new pattern.
 *
 * @param[in] flashes 1..LED_PATTERN_MAX_FLASHES
 * @param[in] now_ms  current tick
 *
 * @return false when the count is out of range.
 */
bool LedPattern_Start(led_pattern_t *p, uint8_t flashes, uint32_t now_ms);

/**
 * @brief Advance the pattern.
 *
 * @return true while the LED should be lit.
 */
bool LedPattern_Process(led_pattern_t *p, uint32_t now_ms);

/** @return true while flashes remain. */
bool LedPattern_IsActive(const led_pattern_t *p);

/**
 * @brief Milliseconds until the next on/off transition.
 *
 * Used to cap the sleep time so the pattern keeps its timing.
 */
uint32_t LedPattern_NextChangeMs(const led_pattern_t *p, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LED_PATTERN_H */
