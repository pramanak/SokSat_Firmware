/*
 * app_clock.h
 *
 * Monotonic millisecond clock that keeps running in STOP2.
 *
 * HAL_GetTick() is driven by SysTick, which PWR_EnterStopMode() suspends, so
 * any timeout built on it stalls as soon as the node actually enters STOP2.
 * The LoRaWAN SysTime is maintained from the RTC and keeps counting across
 * STOP2, so elapsed-time maths (ACK retry throttle, NVM write debounce,
 * sensor pacing) must use AppClock_Ms() instead.
 *
 * Values wrap every ~49 days; always compare with unsigned subtraction.
 */

#ifndef APP_CLOCK_H
#define APP_CLOCK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @return monotonic milliseconds since reset, STOP2-safe. */
uint32_t AppClock_Ms(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CLOCK_H */
