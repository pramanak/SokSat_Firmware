/*
 * led.h
 *
 * Status LED for the collar: one GPIO, driven by a blink pattern.
 *
 * The LED pin is board-specific. The default (PB5) is free on the current
 * STM32WLE5 board; override LED_GPIO_PORT / LED_GPIO_PIN for the new board.
 */

#ifndef LED_H
#define LED_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef LED_GPIO_PORT
#define LED_GPIO_PORT        GPIOB
#endif

#ifndef LED_GPIO_PIN
#define LED_GPIO_PIN         GPIO_PIN_5
#endif

/** 1 when the pin is driven high to light the LED. */
#ifndef LED_GPIO_ACTIVE_HIGH
#define LED_GPIO_ACTIVE_HIGH 1
#endif

/** Flash count used when a beacon argument is 0. */
#define LED_BEACON_DEFAULT_FLASHES  3u

/** @brief Configure the GPIO and leave the LED off. */
void Led_Init(void);

/**
 * @brief Start a beacon: @p flashes blinks of 100 ms on / 150 ms off.
 *
 * @param[in] flashes 1..LED_PATTERN_MAX_FLASHES
 *
 * @return false when the count is out of range.
 */
bool Led_Beacon(uint8_t flashes);

/**
 * @brief Advance the pattern and drive the pin.
 *
 * Call from the main loop; keep the loop running while Led_IsActive() is
 * true (see Led_NextChangeMs()).
 */
void Led_Process(uint32_t now_ms);

/** @return true while the beacon is still flashing. */
bool Led_IsActive(void);

/** @return milliseconds until the next on/off transition. */
uint32_t Led_NextChangeMs(uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LED_H */
