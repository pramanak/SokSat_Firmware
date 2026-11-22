/*
 * led_beacon.h
 *
 * Locating-beacon campaign: after one LED_BEACON downlink the collar repeats
 * the N-flash burst, with a one-second gap, for one minute and then stops.
 * Another downlink starts a fresh campaign; nothing repeats on its own.
 *
 * Pure state, host-testable; led.c drives the GPIO.
 */

#ifndef LED_BEACON_H
#define LED_BEACON_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** How long one downlink keeps the beacon running, milliseconds. */
#define LED_BEACON_WINDOW_MS   60000u

/** Gap between two bursts, milliseconds. */
#define LED_BEACON_GAP_MS      1000u

typedef struct
{
  uint8_t  flashes;       /**< flashes per burst, 0 when idle       */
  uint32_t window_end_ms; /**< campaign ends at this tick           */
  uint32_t next_ms;       /**< next burst is due at this tick        */
  bool     active;        /**< a campaign is running                */
} led_beacon_t;

/** @brief Reset to idle. */
void LedBeacon_Init(led_beacon_t *b, uint32_t now_ms);

/**
 * @brief Start a one-minute campaign.
 *
 * Replaces any campaign already running: the window restarts and the first
 * burst is due at once.
 *
 * @param[in] flashes  flashes per burst, 1..LED_PATTERN_MAX_FLASHES
 *
 * @return false when the count is out of range.
 */
bool LedBeacon_Start(led_beacon_t *b, uint8_t flashes, uint32_t now_ms);

/** @brief Stop the campaign early. */
void LedBeacon_Stop(led_beacon_t *b);

/**
 * @brief Return the flashes to start now, or 0.
 *
 * The burst is followed by LED_BEACON_GAP_MS, so the cycle is burst + gap.
 * No burst starts after the window ends; a running one is not cut.
 *
 * @param[in] led_busy  a pattern is still running on the LED
 */
uint8_t LedBeacon_Poll(led_beacon_t *b, uint32_t now_ms, bool led_busy);

/** @return true while the campaign is running. */
bool LedBeacon_IsActive(const led_beacon_t *b);

/**
 * @brief Milliseconds until the next burst or the end of the window.
 *
 * @return 0 when idle or already due.
 */
uint32_t LedBeacon_NextChangeMs(const led_beacon_t *b, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LED_BEACON_H */
