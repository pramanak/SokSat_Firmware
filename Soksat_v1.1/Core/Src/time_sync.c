/*
 * time_sync.c
 *
 * Wall-clock anchor: Unix epoch base plus the RTC-backed monotonic clock.
 */

#include "time_sync.h"

#include <stddef.h>
#include <string.h>

#include "stm32_systime.h"

#ifndef TIME_SYNC_HOST_TEST
#include "app_clock.h"
#include "flash_if.h"
#include "main.h"
#define TIME_SYNC_TICK()  AppClock_Ms()
#else
/* Host tests provide this counter. */
extern uint32_t TimeSync_TestTick;
#define TIME_SYNC_TICK()  (TimeSync_TestTick)
#endif

/* Dedicated 2 KB flash page before the LoRaWAN NVM page (0x0803F000). */
#define TIME_SYNC_NVM_ADDRESS   0x0803E800UL
#define TIME_SYNC_NVM_MAGIC     0x5453594EU /* "TSYN" */

typedef struct __attribute__((aligned(8)))
{
  uint32_t magic;
  uint32_t epoch_s;
  uint32_t mcu_s;
  int16_t  mcu_ms;
  uint16_t valid;
  uint32_t crc;
  uint32_t reserved;
} time_sync_nvm_t;

typedef struct
{
  uint32_t epoch_s;
  uint32_t mcu_s;
  int16_t  mcu_ms;
  bool     valid;
  bool     dirty;
  uint32_t dirty_tick;
} time_sync_state_t;

static time_sync_state_t s_state;
static time_sync_nvm_t   s_last_nvm;
static uint32_t          s_next_request_ms;

static uint32_t crc32(const uint8_t *data, uint32_t len)
{
  uint32_t crc = 0xFFFFFFFFu;
  uint32_t i;
  uint8_t  bit;

  for (i = 0u; i < len; i++)
  {
    crc ^= data[i];
    for (bit = 0u; bit < 8u; bit++)
    {
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
  }

  return ~crc;
}

static bool time_nvm_read(time_sync_nvm_t *rec)
{
#ifdef TIME_SYNC_HOST_TEST
  (void)rec;
  return false;
#else
  return (FLASH_IF_Read(rec, (const void *)TIME_SYNC_NVM_ADDRESS,
                        sizeof(*rec)) == FLASH_IF_OK);
#endif
}

static bool time_nvm_write(const time_sync_nvm_t *rec)
{
#ifdef TIME_SYNC_HOST_TEST
  (void)rec;
  return true;
#else
  time_sync_nvm_t verify;

  if (FLASH_IF_Erase((void *)TIME_SYNC_NVM_ADDRESS,
                     FLASH_IF_BUFFER_SIZE) != FLASH_IF_OK)
  {
    return false;
  }

  if (FLASH_IF_Write((void *)TIME_SYNC_NVM_ADDRESS, rec,
                     sizeof(*rec)) != FLASH_IF_OK)
  {
    return false;
  }

  if (FLASH_IF_Read(&verify, (const void *)TIME_SYNC_NVM_ADDRESS,
                    sizeof(verify)) != FLASH_IF_OK)
  {
    return false;
  }

  return (memcmp(&verify, rec, sizeof(verify)) == 0);
#endif
}

static int64_t elapsed_ms_since(uint32_t base_s, int16_t base_ms)
{
  SysTime_t now = SysTimeGetMcuTime();

  return ((int64_t)now.Seconds - (int64_t)base_s) * 1000LL
         + ((int32_t)now.SubSeconds - (int32_t)base_ms);
}

void TimeSync_Init(void)
{
  time_sync_nvm_t rec;

  memset(&s_state, 0, sizeof(s_state));
  memset(&s_last_nvm, 0, sizeof(s_last_nvm));
  s_next_request_ms = TIME_SYNC_TICK() + TIME_SYNC_REQUEST_PERIOD_MS;

  if (time_nvm_read(&rec) == false)
  {
    return;
  }

  if ((rec.magic != TIME_SYNC_NVM_MAGIC) || (rec.valid != 1u) ||
      (rec.epoch_s == 0u))
  {
    return;
  }

  if (rec.crc != crc32((const uint8_t *)&rec,
                       (uint32_t)offsetof(time_sync_nvm_t, crc)))
  {
    return;
  }

  /* A large negative delta means the RTC lost power and restarted at zero.
   * The stored wall time is then unusable; wait for a fresh network sync. */
  if (elapsed_ms_since(rec.mcu_s, rec.mcu_ms) < -1000LL)
  {
    return;
  }

  s_state.epoch_s = rec.epoch_s;
  s_state.mcu_s   = rec.mcu_s;
  s_state.mcu_ms  = rec.mcu_ms;
  s_state.valid   = true;
  s_last_nvm      = rec;
}

bool TimeSync_Process(void)
{
  time_sync_nvm_t rec;

  if (s_state.dirty == false)
  {
    return false;
  }

  /* Defer the flash write past the downlink receive windows. */
  if ((uint32_t)(TIME_SYNC_TICK() - s_state.dirty_tick) < 1000u)
  {
    return false;
  }

  /* The same second anchored again does not need another erase cycle. */
  if ((s_last_nvm.magic == TIME_SYNC_NVM_MAGIC) &&
      (s_last_nvm.valid == 1u) &&
      (s_last_nvm.epoch_s == s_state.epoch_s))
  {
    int64_t anchor_delta_ms =
        ((int64_t)s_state.mcu_s - (int64_t)s_last_nvm.mcu_s) * 1000LL
        + ((int32_t)s_state.mcu_ms - (int32_t)s_last_nvm.mcu_ms);

    if ((anchor_delta_ms < 1000LL) && (anchor_delta_ms > -1000LL))
    {
      s_state.dirty = false;
      return false;
    }
  }

  memset(&rec, 0, sizeof(rec));
  rec.magic   = TIME_SYNC_NVM_MAGIC;
  rec.epoch_s = s_state.epoch_s;
  rec.mcu_s   = s_state.mcu_s;
  rec.mcu_ms  = s_state.mcu_ms;
  rec.valid   = 1u;
  rec.crc     = crc32((const uint8_t *)&rec,
                      (uint32_t)offsetof(time_sync_nvm_t, crc));

  if (time_nvm_write(&rec) == false)
  {
    /* Keep the dirty flag so the next call retries. */
    return false;
  }

  s_last_nvm    = rec;
  s_state.dirty = false;
  return true;
}

bool TimeSync_SetUnix(uint32_t unix_s)
{
  SysTime_t mcu;

  if (unix_s == 0u)
  {
    return false;
  }

  mcu = SysTimeGetMcuTime();

  s_state.epoch_s    = unix_s;
  s_state.mcu_s      = mcu.Seconds;
  s_state.mcu_ms     = mcu.SubSeconds;
  s_state.valid      = true;
  s_state.dirty      = true;
  s_state.dirty_tick = TIME_SYNC_TICK();

  return true;
}

bool TimeSync_GetUnix(uint32_t *unix_s)
{
  int64_t elapsed_ms;

  if ((unix_s == NULL) || (s_state.valid == false))
  {
    return false;
  }

  elapsed_ms = elapsed_ms_since(s_state.mcu_s, s_state.mcu_ms);
  if (elapsed_ms < 0LL)
  {
    /* The RTC went backwards: the anchor no longer applies. */
    return false;
  }

  *unix_s = s_state.epoch_s + (uint32_t)(elapsed_ms / 1000LL);
  return true;
}

bool TimeSync_IsValid(void)
{
  return s_state.valid;
}

bool TimeSync_IsDirty(void)
{
  return s_state.dirty;
}

bool TimeSync_RequestDue(void)
{
  return (int32_t)(TIME_SYNC_TICK() - s_next_request_ms) >= 0;
}

void TimeSync_OnRequestSent(void)
{
  s_next_request_ms = TIME_SYNC_TICK() + TIME_SYNC_REQUEST_PERIOD_MS;
}

void TimeSync_OnRequestDeferred(void)
{
  s_next_request_ms = TIME_SYNC_TICK() + TIME_SYNC_REQUEST_RETRY_MS;
}

uint32_t TimeSync_GpsToUnix(uint32_t gps_s)
{
  if (gps_s == 0u)
  {
    return 0u;
  }

  return gps_s + TIME_SYNC_GPS_EPOCH_UNIX - TIME_SYNC_GPS_LEAP_SECONDS;
}
