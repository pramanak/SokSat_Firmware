/*
 * test_led_beacon.c
 *
 * Host tests for the one-minute locating-beacon campaign.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/led_beacon.c \
 *       Soksat_v1.1/Core/Src/led_pattern.c tests/test_led_beacon.c \
 *       -o /tmp/test_led_beacon
 *   /tmp/test_led_beacon
 */

#include <stdint.h>
#include <stdio.h>

#include "led_beacon.h"
#include "led_pattern.h"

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

#define BURST_MS   LedPattern_DurationMs(3u)  /* 600 ms */
#define CYCLE_MS   (BURST_MS + LED_BEACON_GAP_MS)

static int test_init(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 1234u);
  CHECK(LedBeacon_IsActive(&b) == false);
  CHECK(LedBeacon_NextChangeMs(&b, 1234u) == 0u);
  CHECK(LedBeacon_Poll(&b, 1234u, false) == 0u);
  CHECK(b.flashes == 0u);

  return 0;
}

static int test_start_validation(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);

  CHECK(LedBeacon_Start(&b, 0u, 0u) == false);
  CHECK(LedBeacon_Start(&b, LED_PATTERN_MAX_FLASHES + 1u, 0u) == false);
  CHECK(LedBeacon_IsActive(&b) == false);

  CHECK(LedBeacon_Start(&b, 1u, 0u) == true);
  CHECK(LedBeacon_IsActive(&b) == true);
  CHECK(LedBeacon_Start(&b, LED_PATTERN_MAX_FLASHES, 0u) == true);
  CHECK(b.flashes == LED_PATTERN_MAX_FLASHES);

  return 0;
}

static int test_burst_cycle(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);

  /* The first burst is due at once. */
  CHECK(LedBeacon_NextChangeMs(&b, 0u) == 0u);
  CHECK(LedBeacon_Poll(&b, 0u, false) == 3u);

  /* Cycle is the 600 ms burst plus the 1 s gap. */
  CHECK(LedBeacon_NextChangeMs(&b, 0u) == CYCLE_MS);
  CHECK(LedBeacon_Poll(&b, CYCLE_MS - 1u, false) == 0u);
  CHECK(LedBeacon_Poll(&b, CYCLE_MS, false) == 3u);
  CHECK(LedBeacon_Poll(&b, 2u * CYCLE_MS, false) == 3u);

  return 0;
}

static int test_busy_defers(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);
  CHECK(LedBeacon_Poll(&b, 0u, false) == 3u);

  /* A pattern is still running: the next burst waits for it. */
  CHECK(LedBeacon_Poll(&b, CYCLE_MS, true) == 0u);
  CHECK(LedBeacon_Poll(&b, CYCLE_MS + 100u, false) == 3u);

  return 0;
}

static int test_window_stops(void)
{
  led_beacon_t b;
  uint32_t t = 0u;
  unsigned bursts = 0u;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);

  /* 60 000 / 1 600 = 37.5, so the last burst starts at 59 200 ms. */
  while (t < LED_BEACON_WINDOW_MS)
  {
    if (LedBeacon_Poll(&b, t, false) != 0u)
    {
      bursts++;
    }

    t += CYCLE_MS;
  }

  CHECK(bursts == 38u);
  CHECK(LedBeacon_IsActive(&b) == true);

  /* One more tick after the window: it stops on its own. */
  CHECK(LedBeacon_Poll(&b, LED_BEACON_WINDOW_MS, false) == 0u);
  CHECK(LedBeacon_IsActive(&b) == false);
  CHECK(LedBeacon_NextChangeMs(&b, LED_BEACON_WINDOW_MS) == 0u);

  /* It stays quiet until another downlink. */
  CHECK(LedBeacon_Poll(&b, 10u * LED_BEACON_WINDOW_MS, false) == 0u);

  return 0;
}

static int test_last_tick_reports_window_end(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);
  CHECK(LedBeacon_Poll(&b, 0u, false) == 3u);

  /* Last burst starts at 59 200 and ends at 59 800; the next would be at
   * 60 800, past the window, so the loop wakes at 60 000 instead. */
  CHECK(LedBeacon_Poll(&b, 59200u, false) == 3u);
  CHECK(LedBeacon_NextChangeMs(&b, 59900u) == 100u);

  return 0;
}

static int test_retrigger(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);
  CHECK(LedBeacon_Poll(&b, 0u, false) == 3u);

  /* A second downlink restarts the window and fires at once. */
  CHECK(LedBeacon_Start(&b, 5u, 30000u) == true);
  CHECK(LedBeacon_Poll(&b, 30000u, false) == 5u);
  CHECK(LedBeacon_NextChangeMs(&b, 30000u) ==
        LedPattern_DurationMs(5u) + LED_BEACON_GAP_MS);

  /* The new window runs from 30 000 to 90 000 and then stops. */
  CHECK(LedBeacon_Poll(&b, 90000u, false) == 0u);
  CHECK(LedBeacon_IsActive(&b) == false);

  return 0;
}

static int test_stop(void)
{
  led_beacon_t b;

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_Start(&b, 3u, 0u) == true);
  CHECK(LedBeacon_Poll(&b, 0u, false) == 3u);

  LedBeacon_Stop(&b);
  CHECK(LedBeacon_IsActive(&b) == false);
  CHECK(LedBeacon_Poll(&b, CYCLE_MS, false) == 0u);

  return 0;
}

static int test_tick_wrap(void)
{
  led_beacon_t b;
  const uint32_t start = 0xFFFFF000u;

  LedBeacon_Init(&b, start);
  CHECK(LedBeacon_Start(&b, 3u, start) == true);
  CHECK(LedBeacon_Poll(&b, start, false) == 3u);

  /* start + 1 600 = 0xFFFFF640, still just below the wrap. */
  CHECK(LedBeacon_Poll(&b, 0xFFFFF63Fu, false) == 0u);
  CHECK(LedBeacon_Poll(&b, 0xFFFFF640u, false) == 3u);

  return 0;
}

static int test_null(void)
{
  led_beacon_t b;

  LedBeacon_Init(NULL, 0u);
  CHECK(LedBeacon_Start(NULL, 3u, 0u) == false);
  CHECK(LedBeacon_Poll(NULL, 0u, false) == 0u);
  CHECK(LedBeacon_IsActive(NULL) == false);
  CHECK(LedBeacon_NextChangeMs(NULL, 0u) == 0u);
  LedBeacon_Stop(NULL);

  LedBeacon_Init(&b, 0u);
  CHECK(LedBeacon_IsActive(&b) == false);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_init();
  failures += test_start_validation();
  failures += test_burst_cycle();
  failures += test_busy_defers();
  failures += test_window_stops();
  failures += test_last_tick_reports_window_end();
  failures += test_retrigger();
  failures += test_stop();
  failures += test_tick_wrap();
  failures += test_null();

  if (failures != 0)
  {
    printf("FAILED: %d test(s)\n", failures);
    return 1;
  }

  printf("PASS: %u checks\n", g_checks);
  return 0;
}
