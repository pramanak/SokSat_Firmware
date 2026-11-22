/*
 * led_pattern.c
 *
 * Blink pattern state machine. See led_pattern.h.
 */

#include "led_pattern.h"

#include <string.h>

static int32_t elapsed(uint32_t now, uint32_t then)
{
  return (int32_t)(now - then);
}

uint32_t LedPattern_DurationMs(uint8_t flashes)
{
  if (flashes == 0u)
  {
    return 0u;
  }

  /* One on-phase per flash, one off-phase between two flashes. */
  return ((uint32_t)flashes * LED_PATTERN_ON_MS)
         + (((uint32_t)flashes - 1u) * LED_PATTERN_OFF_MS);
}

static uint32_t phase_length(const led_pattern_t *p)
{
  return p->on ? LED_PATTERN_ON_MS : LED_PATTERN_OFF_MS;
}

void LedPattern_Init(led_pattern_t *p)
{
  if (p == NULL)
  {
    return;
  }

  memset(p, 0, sizeof(*p));
  p->on = false;
}

bool LedPattern_Start(led_pattern_t *p, uint8_t flashes, uint32_t now_ms)
{
  if (p == NULL)
  {
    return false;
  }

  if ((flashes == 0u) || (flashes > LED_PATTERN_MAX_FLASHES))
  {
    return false;
  }

  p->total       = flashes;
  p->done        = 0u;
  p->active      = true;
  p->on          = true;
  p->phase_start = now_ms;

  return true;
}

bool LedPattern_Process(led_pattern_t *p, uint32_t now_ms)
{
  if ((p == NULL) || (p->active == false))
  {
    return false;
  }

  while (elapsed(now_ms, p->phase_start) >= (int32_t)phase_length(p))
  {
    p->phase_start += phase_length(p);

    if (p->on == true)
    {
      /* End of an on-phase: one flash completed. */
      p->on = false;
      p->done++;

      if (p->done >= p->total)
      {
        p->active = false;
        p->on     = false;
        return false;
      }
    }
    else
    {
      p->on = true;
    }
  }

  return p->on;
}

bool LedPattern_IsActive(const led_pattern_t *p)
{
  return (p == NULL) ? false : p->active;
}

uint32_t LedPattern_NextChangeMs(const led_pattern_t *p, uint32_t now_ms)
{
  int32_t left;

  if ((p == NULL) || (p->active == false))
  {
    return 0u;
  }

  left = (int32_t)phase_length(p) - elapsed(now_ms, p->phase_start);
  if (left < 0)
  {
    left = 0;
  }

  return (uint32_t)left;
}
