/*
 * test_time_sync.c
 *
 * Host test for the wall-clock anchor maths. The RTC and flash are mocked:
 * SysTimeGetMcuTime() returns a controllable value and the NVM write is a
 * no-op that reports success.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror -DTIME_SYNC_HOST_TEST \
 *       -I Soksat_v1.1/Core/Inc -I Soksat_v1.1/Utilities/misc \
 *       Soksat_v1.1/Core/Src/time_sync.c tests/test_time_sync.c \
 *       -o /tmp/test_time_sync
 *   /tmp/test_time_sync
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "time_sync.h"
#include "stm32_systime.h"

uint32_t TimeSync_TestTick;

static SysTime_t g_mcu;

SysTime_t SysTimeGetMcuTime(void)
{
  return g_mcu;
}

static void set_mcu(uint32_t seconds, int16_t millis)
{
  g_mcu.Seconds = seconds;
  g_mcu.SubSeconds = millis;
}

static unsigned g_checks;

#define CHECK(cond)                                                          \
  do                                                                         \
  {                                                                          \
    g_checks++;                                                              \
    if (!(cond))                                                             \
    {                                                                        \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
      return 1;                                                              \
    }                                                                        \
  } while (0)

static int test_initial_state(void)
{
  TimeSync_Init();

  CHECK(TimeSync_IsValid() == false);
  CHECK(TimeSync_IsDirty() == false);
  CHECK(TimeSync_GetUnix(NULL) == false);

  {
    uint32_t now = 123u;
    CHECK(TimeSync_GetUnix(&now) == false);
  }

  CHECK(TimeSync_SetUnix(0u) == false);
  CHECK(TimeSync_SetUnix(1u) == true);
  CHECK(TimeSync_IsValid() == true);

  return 0;
}

static int test_elapsed_seconds(void)
{
  uint32_t now = 0u;

  TimeSync_Init();
  set_mcu(100u, 0);
  CHECK(TimeSync_SetUnix(1794377000u) == true);
  CHECK(TimeSync_GetUnix(&now) == true);
  CHECK(now == 1794377000u);

  set_mcu(160u, 500);
  CHECK(TimeSync_GetUnix(&now) == true);
  CHECK(now == 1794377060u);

  set_mcu(220u, 999);
  CHECK(TimeSync_GetUnix(&now) == true);
  CHECK(now == 1794377120u);

  return 0;
}

static int test_rtc_reset_invalidates_read(void)
{
  uint32_t now = 0u;

  TimeSync_Init();
  set_mcu(100u, 0);
  CHECK(TimeSync_SetUnix(1794377000u) == true);

  /* RTC restarted at zero: the anchor is from a previous power cycle. */
  set_mcu(90u, 0);
  CHECK(TimeSync_GetUnix(&now) == false);

  return 0;
}

static int test_persist_once(void)
{
  TimeSync_Init();
  set_mcu(100u, 0);
  TimeSync_TestTick = 0u;

  CHECK(TimeSync_SetUnix(1794377000u) == true);
  CHECK(TimeSync_IsDirty() == true);
  CHECK(TimeSync_Process() == false); /* less than one second elapsed */

  TimeSync_TestTick = 1000u;
  CHECK(TimeSync_Process() == true);
  CHECK(TimeSync_IsDirty() == false);
  CHECK(TimeSync_Process() == false); /* nothing left to write */

  /* Same second, same anchor: no second erase cycle. */
  CHECK(TimeSync_SetUnix(1794377000u) == true);
  CHECK(TimeSync_IsDirty() == true);
  TimeSync_TestTick = 2000u;
  CHECK(TimeSync_Process() == false);
  CHECK(TimeSync_IsDirty() == false);

  return 0;
}

static int test_gps_conversion(void)
{
  CHECK(TimeSync_GpsToUnix(0u) == 0u);
  CHECK(TimeSync_GpsToUnix(1000u) ==
        (1000u + TIME_SYNC_GPS_EPOCH_UNIX - TIME_SYNC_GPS_LEAP_SECONDS));

  return 0;
}

static int test_request_period(void)
{
  TimeSync_TestTick = 0u;
  TimeSync_Init();

  CHECK(TIME_SYNC_REQUEST_PERIOD_MS == 3600000u);

  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = TIME_SYNC_REQUEST_PERIOD_MS - 1u;
  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = TIME_SYNC_REQUEST_PERIOD_MS;
  CHECK(TimeSync_RequestDue() == true);

  /* A queued request re-arms a full hour later. */
  TimeSync_OnRequestSent();
  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = (2u * TIME_SYNC_REQUEST_PERIOD_MS) - 1u;
  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = 2u * TIME_SYNC_REQUEST_PERIOD_MS;
  CHECK(TimeSync_RequestDue() == true);

  /* A rejected request retries after a minute, not after an hour. */
  TimeSync_OnRequestDeferred();
  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = (2u * TIME_SYNC_REQUEST_PERIOD_MS)
                      + TIME_SYNC_REQUEST_RETRY_MS;
  CHECK(TimeSync_RequestDue() == true);

  /* The schedule survives the 32-bit tick wrap. */
  TimeSync_TestTick = 0xFFFF0000u;
  TimeSync_Init();
  CHECK(TimeSync_RequestDue() == false);
  TimeSync_TestTick = 0xFFFF0000u + TIME_SYNC_REQUEST_PERIOD_MS;
  CHECK(TimeSync_RequestDue() == true);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_initial_state();
  failures += test_elapsed_seconds();
  failures += test_rtc_reset_invalidates_read();
  failures += test_persist_once();
  failures += test_gps_conversion();
  failures += test_request_period();

  if (failures == 0)
  {
    printf("PASS: %u time sync checks\n", g_checks);
  }
  else
  {
    printf("FAILED: %d case(s)\n", failures);
  }

  return failures;
}
