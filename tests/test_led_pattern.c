/*
 * test_led_pattern.c
 *
 * Host tests for the status-LED blink pattern.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/led_pattern.c tests/test_led_pattern.c \
 *       -o /tmp/test_led_pattern
 *   /tmp/test_led_pattern
 */

#include <stdint.h>
#include <stdio.h>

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

static int test_init(void)
{
  led_pattern_t p;

  LedPattern_Init(&p);

  CHECK(p.active == false);
  CHECK(p.on == false);
  CHECK(LedPattern_IsActive(&p) == false);
  CHECK(LedPattern_Process(&p, 0u) == false);
  CHECK(LedPattern_NextChangeMs(&p, 0u) == 0u);

  return 0;
}

static int test_three_flashes(void)
{
  led_pattern_t p;

  LedPattern_Init(&p);
  CHECK(LedPattern_Start(&p, 3u, 1000u) == true);

  /* Flash 1: on 1000..1100, off 1100..1250. */
  CHECK(LedPattern_Process(&p, 1000u) == true);
  CHECK(LedPattern_Process(&p, 1099u) == true);
  CHECK(LedPattern_Process(&p, 1100u) == false);
  CHECK(LedPattern_Process(&p, 1249u) == false);

  /* Flash 2: on 1250..1350. */
  CHECK(LedPattern_Process(&p, 1250u) == true);
  CHECK(LedPattern_Process(&p, 1350u) == false);

  /* Flash 3: off until 1500, on 1500..1600, then done. */
  CHECK(LedPattern_Process(&p, 1400u) == false);
  CHECK(LedPattern_Process(&p, 1500u) == true);
  CHECK(LedPattern_Process(&p, 1600u) == false);
  CHECK(LedPattern_IsActive(&p) == false);
  CHECK(LedPattern_Process(&p, 5000u) == false);

  return 0;
}

static int test_counts(void)
{
  led_pattern_t p;

  LedPattern_Init(&p);
  CHECK(LedPattern_Start(&p, 0u, 0u) == false);
  CHECK(LedPattern_Start(&p, LED_PATTERN_MAX_FLASHES + 1u, 0u) == false);
  CHECK(LedPattern_IsActive(&p) == false);

  CHECK(LedPattern_Start(&p, 1u, 0u) == true);
  CHECK(LedPattern_Process(&p, 100u) == false);
  CHECK(LedPattern_IsActive(&p) == false);

  return 0;
}

static int test_next_change(void)
{
  led_pattern_t p;

  LedPattern_Init(&p);
  LedPattern_Start(&p, 2u, 1000u);

  CHECK(LedPattern_NextChangeMs(&p, 1000u) == LED_PATTERN_ON_MS);
  CHECK(LedPattern_NextChangeMs(&p, 1050u) == LED_PATTERN_ON_MS - 50u);
  CHECK(LedPattern_NextChangeMs(&p, 5000u) == 0u);

  return 0;
}

static int test_late_poll(void)
{
  led_pattern_t p;

  /* The main loop can be busy for several phases; the pattern must catch
   * up instead of stalling. */
  LedPattern_Init(&p);
  LedPattern_Start(&p, 2u, 0u);

  CHECK(LedPattern_Process(&p, 1000u) == false);
  CHECK(LedPattern_IsActive(&p) == false);

  return 0;
}

static int test_tick_wrap(void)
{
  led_pattern_t p;
  uint32_t start = 0xFFFFFF00u;

  LedPattern_Init(&p);
  LedPattern_Start(&p, 2u, start);

  CHECK(LedPattern_Process(&p, start) == true);
  CHECK(LedPattern_Process(&p, start + 100u) == false);
  CHECK(LedPattern_Process(&p, start + 250u) == true);

  return 0;
}

static int test_duration(void)
{
  /* 100 ms on per flash, 150 ms between two flashes. */
  CHECK(LedPattern_DurationMs(0u) == 0u);
  CHECK(LedPattern_DurationMs(1u) == 100u);
  CHECK(LedPattern_DurationMs(2u) == 350u);
  CHECK(LedPattern_DurationMs(3u) == 600u);
  CHECK(LedPattern_DurationMs(5u) == 1100u);
  CHECK(LedPattern_DurationMs(LED_PATTERN_MAX_FLASHES) == 2350u);

  return 0;
}

static int test_null(void)
{
  led_pattern_t p;

  LedPattern_Init(NULL);
  CHECK(LedPattern_Start(NULL, 1u, 0u) == false);
  CHECK(LedPattern_Process(NULL, 0u) == false);
  CHECK(LedPattern_IsActive(NULL) == false);
  CHECK(LedPattern_NextChangeMs(NULL, 0u) == 0u);

  LedPattern_Init(&p);
  CHECK(LedPattern_IsActive(&p) == false);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_init();
  failures += test_three_flashes();
  failures += test_counts();
  failures += test_next_change();
  failures += test_late_poll();
  failures += test_duration();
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
