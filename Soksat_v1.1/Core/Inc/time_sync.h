/*
 * time_sync.h
 *
 * Wall-clock time for the Soksat collar.
 *
 * The STM32WL RTC is configured in RTC_BINARY_ONLY mode and drives
 * UTIL_TIMER and the radio planner. Rewriting RTC->SSR would break both,
 * so wall time is kept as an offset instead:
 *
 *     unix_time = epoch_base + (monotonic_now - monotonic_base)
 *
 * The monotonic counter comes from SysTimeGetMcuTime(), which is backed by
 * the RTC binary counter plus its MSB tick register. It keeps counting in
 * STOP2 and across an MCU reset. The anchor is persisted in a dedicated
 * flash page so the time survives a reboot.
 */

#ifndef TIME_SYNC_H
#define TIME_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Unix time of the GPS epoch (1980-01-06 00:00:00 UTC). */
#define TIME_SYNC_GPS_EPOCH_UNIX    315964800u

/** GPS-UTC leap-second offset at the time of writing (2017-present). */
#define TIME_SYNC_GPS_LEAP_SECONDS  18u

/** How often the collar re-requests network time (1 hour). */
#define TIME_SYNC_REQUEST_PERIOD_MS  (60u * 60u * 1000u)

/** Retry delay when the request could not be queued (1 minute). */
#define TIME_SYNC_REQUEST_RETRY_MS   (60u * 1000u)

/**
 * @brief Load the persisted time anchor, if it is still usable.
 *
 * Must be called after the RTC/timer subsystem and FLASH_IF are
 * initialised.
 */
void TimeSync_Init(void);

/**
 * @brief Persist a pending anchor update.
 *
 * The write is delayed by about one second after TimeSync_SetUnix() so it
 * cannot collide with the receive window that follows a downlink.
 *
 * @return true when a flash write was performed.
 */
bool TimeSync_Process(void);

/**
 * @brief Set wall time from a Unix timestamp.
 *
 * @param[in] unix_s  seconds since 1970-01-01 00:00:00 UTC
 *
 * @return false for an invalid (zero) timestamp.
 */
bool TimeSync_SetUnix(uint32_t unix_s);

/**
 * @brief Read the current wall time.
 *
 * @param[out] unix_s  seconds since 1970-01-01 00:00:00 UTC
 *
 * @return false when no valid anchor exists, or when the RTC appears to
 *         have been reset since the anchor was taken.
 */
bool TimeSync_GetUnix(uint32_t *unix_s);

/** @return true when a wall-clock anchor is available. */
bool TimeSync_IsValid(void);

/** @return true when a flash write is still pending. */
bool TimeSync_IsDirty(void);

/**
 * @brief True when the periodic DeviceTimeReq is due.
 *
 * The anchor is only as good as the LSE behind it: a +/-20 ppm crystal
 * drifts about 1.7 s per day, so the +/-2 s acceptance target would expire
 * roughly a day after the join sync. Requesting network time hourly keeps
 * the worst-case error near 70 ms plus the MAC round trip.
 */
bool TimeSync_RequestDue(void);

/** @brief Re-arm the periodic request one hour after it was queued. */
void TimeSync_OnRequestSent(void);

/** @brief Re-arm the periodic request shortly after a failed queue. */
void TimeSync_OnRequestDeferred(void);

/**
 * @brief Convert a LoRaWAN DeviceTimeAns GPS timestamp to Unix UTC.
 *
 * The LoRaWAN MAC time is in the GPS epoch and GPS runs ahead of UTC by
 * the current leap-second count.
 */
uint32_t TimeSync_GpsToUnix(uint32_t gps_s);

#ifdef __cplusplus
}
#endif

#endif /* TIME_SYNC_H */
