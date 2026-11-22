/*
 * app_clock.c
 *
 * STOP2-safe millisecond clock, see app_clock.h.
 */

#include "app_clock.h"

#include "stm32_systime.h"

uint32_t AppClock_Ms(void)
{
  return (uint32_t)SysTimeToMs(SysTimeGet());
}
