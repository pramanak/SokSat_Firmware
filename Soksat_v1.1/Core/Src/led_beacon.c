/*
 * led_beacon.c
 *
 * Locating-beacon campaign scheduler. See led_beacon.h.
 */

#include "led_beacon.h"

#include <stddef.h>

#include "led_pattern.h"

void LedBeacon_Init(led_beacon_t *b, uint32_t now_ms)
{
  if (b == NULL)
  {
    return;
  }

  b->flashes       = 0u;
  b->window_end_ms = now_ms;
  b->next_ms       = now_ms;
  b->active        = false;
}

bool LedBeacon_Start(led_beacon_t *b, uint8_t flashes, uint32_t now_ms)
{
  if (b == NULL)
  {
    return false;
  }

  if ((flashes == 0u) || (flashes > LED_PATTERN_MAX_FLASHES))
  {
    return false;
  }

  b->flashes       = flashes;
  b->window_end_ms = now_ms + LED_BEACON_WINDOW_MS;
  b->next_ms       = now_ms;
  b->active        = true;
  return true;
}

void LedBeacon_Stop(led_beacon_t *b)
{
  if (b == NULL)
  {
    return;
  }

  b->active  = false;
  b->flashes = 0u;
}

uint8_t LedBeacon_Poll(led_beacon_t *b, uint32_t now_ms, bool led_busy)
{
  if ((b == NULL) || (b->active == false))
  {
    return 0u;
  }

  /* The window closes even if a burst is still running; the pattern itself
   * is never cut, it just does not start another one. */
  if ((int32_t)(now_ms - b->window_end_ms) >= 0)
  {
    b->active  = false;
    b->flashes = 0u;
    return 0u;
  }

  if (led_busy == true)
  {
    return 0u;
  }

  if ((int32_t)(now_ms - b->next_ms) < 0)
  {
    return 0u;
  }

  b->next_ms = now_ms + LedPattern_DurationMs(b->flashes) + LED_BEACON_GAP_MS;
  return b->flashes;
}

bool LedBeacon_IsActive(const led_beacon_t *b)
{
  return ((b == NULL) || (b->active == false)) ? false : true;
}

uint32_t LedBeacon_NextChangeMs(const led_beacon_t *b, uint32_t now_ms)
{
  int32_t  left;
  uint32_t next;

  if ((b == NULL) || (b->active == false))
  {
    return 0u;
  }

  next = b->next_ms;
  if ((int32_t)(b->window_end_ms - next) < 0)
  {
    next = b->window_end_ms;
  }

  left = (int32_t)(next - now_ms);
  if (left < 0)
  {
    left = 0;
  }

  return (uint32_t)left;
}
