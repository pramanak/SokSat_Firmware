/*
 * led_status.c
 *
 * Repeat scheduler for the autonomous LED patterns. See led_status.h.
 */

#include "led_status.h"

#include <stddef.h>

static led_status_condition_t select_condition(bool not_joined,
                                               bool emergency)
{
  if (emergency == true)
  {
    return LED_STATUS_EMERGENCY;
  }

  if (not_joined == true)
  {
    return LED_STATUS_NOT_JOINED;
  }

  return LED_STATUS_NONE;
}

void LedStatus_Init(led_status_t *s, uint32_t now_ms)
{
  if (s == NULL)
  {
    return;
  }

  s->armed         = LED_STATUS_NONE;
  s->next_ms       = now_ms;
  s->hold_until_ms = now_ms;
}

uint8_t LedStatus_Poll(led_status_t *s, uint32_t now_ms, bool not_joined,
                       bool emergency, bool led_busy)
{
  led_status_condition_t want;
  uint8_t  flashes;
  uint32_t period_ms;

  if (s == NULL)
  {
    return 0u;
  }

  want = select_condition(not_joined, emergency);

  if (want != s->armed)
  {
    /* A new condition is shown as soon as the LED is free. */
    s->armed   = want;
    s->next_ms = now_ms;
  }

  if (want == LED_STATUS_NONE)
  {
    return 0u;
  }

  /* Never cut a running pattern: the caller retries when it ends. */
  if (led_busy == true)
  {
    return 0u;
  }

  if (((int32_t)(now_ms - s->next_ms) < 0) ||
      ((int32_t)(now_ms - s->hold_until_ms) < 0))
  {
    return 0u;
  }

  if (want == LED_STATUS_EMERGENCY)
  {
    flashes   = LED_STATUS_EMERGENCY_FLASHES;
    period_ms = LED_STATUS_EMERGENCY_PERIOD_MS;
  }
  else
  {
    flashes   = LED_STATUS_JOIN_FLASHES;
    period_ms = LED_STATUS_JOIN_PERIOD_MS;
  }

  s->next_ms = now_ms + period_ms;
  return flashes;
}

void LedStatus_HoldOff(led_status_t *s, uint32_t now_ms, uint32_t hold_ms)
{
  uint32_t until;

  if (s == NULL)
  {
    return;
  }

  until = now_ms + hold_ms;

  if ((int32_t)(until - s->hold_until_ms) > 0)
  {
    s->hold_until_ms = until;
  }
}

bool LedStatus_IsArmed(const led_status_t *s)
{
  return ((s == NULL) || (s->armed == LED_STATUS_NONE)) ? false : true;
}

uint32_t LedStatus_NextChangeMs(const led_status_t *s, uint32_t now_ms)
{
  int32_t  left;
  uint32_t next;

  if ((s == NULL) || (s->armed == LED_STATUS_NONE))
  {
    return 0u;
  }

  /* The quiet window can be later than the next repeat. */
  next = s->next_ms;
  if ((int32_t)(s->hold_until_ms - next) > 0)
  {
    next = s->hold_until_ms;
  }

  left = (int32_t)(next - now_ms);
  if (left < 0)
  {
    left = 0;
  }

  return (uint32_t)left;
}
