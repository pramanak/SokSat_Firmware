/*
 * led_status.h
 *
 * Autonomous status patterns for the collar LED: a failed join and the
 * emergency power state. Neither needs a downlink, so an operator can see
 * the state of a collar in the pen.
 *
 * The downlink beacon (led.h) has priority: these patterns only start when
 * the LED is idle, and a beacon restarts the pattern unconditionally.
 *
 * Pure state, host-testable; led.c drives the GPIO.
 */

#ifndef LED_STATUS_H
#define LED_STATUS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Double-blink shown while the join is failing (350 ms total). */
#define LED_STATUS_JOIN_FLASHES        2u

/** Repeat period of the join-failure pattern. */
#define LED_STATUS_JOIN_PERIOD_MS      10000u

/** Long burst shown in the emergency state (1.1 s total). */
#define LED_STATUS_EMERGENCY_FLASHES   5u

/** Repeat period of the emergency pattern. */
#define LED_STATUS_EMERGENCY_PERIOD_MS 60000u

/** Quiet gap after the beacon campaign before a status pattern may start. */
#define LED_STATUS_BEACON_GAP_MS       1000u

typedef enum
{
  LED_STATUS_NONE = 0,
  LED_STATUS_NOT_JOINED,
  LED_STATUS_EMERGENCY
} led_status_condition_t;

typedef struct
{
  led_status_condition_t armed;         /**< condition being shown      */
  uint32_t next_ms;                     /**< tick of the next repeat    */
  uint32_t hold_until_ms;               /**< quiet window (after a beacon) */
} led_status_t;

/** @brief Reset to idle, with no condition armed. */
void LedStatus_Init(led_status_t *s, uint32_t now_ms);

/**
 * @brief Decide whether a status pattern must start now.
 *
 * A new condition fires at once, including a change from one condition to
 * the other; the same condition repeats every period. Emergency wins over
 * a failed join. A pattern that is already running is never cut short, so
 * the caller passes @p led_busy and the new pattern starts when it ends.
 *
 * @param[in] not_joined  a join attempt failed and the node is unjoined
 * @param[in] emergency   the power state is POWER_STATE_EMERGENCY
 * @param[in] led_busy    a pattern (beacon or status) is still running
 *
 * @return flashes to start (1..LED_PATTERN_MAX_FLASHES), or 0 for nothing.
 */
uint8_t LedStatus_Poll(led_status_t *s, uint32_t now_ms, bool not_joined,
                       bool emergency, bool led_busy);

/**
 * @brief Keep status patterns quiet for a while, e.g. after a beacon.
 *
 * The hold-off also delays a condition that appears inside the window, so a
 * burst cannot start right after an operator beacon. A longer hold already
 * in place is kept.
 *
 * @param[in] now_ms   tick when the quiet window starts
 * @param[in] hold_ms  quiet time from now, milliseconds
 */
void LedStatus_HoldOff(led_status_t *s, uint32_t now_ms, uint32_t hold_ms);

/** @return true when a condition is armed (whether or not it is due). */
bool LedStatus_IsArmed(const led_status_t *s);

/**
 * @brief Milliseconds until the next status pattern is due.
 *
 * @return 0 when nothing is armed or the pattern is already due.
 */
uint32_t LedStatus_NextChangeMs(const led_status_t *s, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LED_STATUS_H */
