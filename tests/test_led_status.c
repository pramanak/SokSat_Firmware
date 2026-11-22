/*
 * test_led_status.c
 *
 * Host tests for the autonomous LED patterns (failed join, emergency).
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/led_status.c tests/test_led_status.c \
 *       -o /tmp/test_led_status
 *   /tmp/test_led_status
 */

#include <stdint.h>
#include <stdio.h>

#include "led_status.h"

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
  led_status_t s;

  LedStatus_Init(&s, 1234u);
  CHECK(LedStatus_IsArmed(&s) == false);
  CHECK(LedStatus_NextChangeMs(&s, 1234u) == 0u);
  CHECK(LedStatus_Poll(&s, 1234u, false, false, false) == 0u);

  return 0;
}

static int test_join_pattern(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);

  /* A failed join fires at once. */
  CHECK(LedStatus_Poll(&s, 1000u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);
  CHECK(LedStatus_IsArmed(&s) == true);

  /* Not again inside the period. */
  CHECK(LedStatus_Poll(&s, 1000u, true, false, false) == 0u);
  CHECK(LedStatus_NextChangeMs(&s, 1000u) == LED_STATUS_JOIN_PERIOD_MS);
  CHECK(LedStatus_Poll(&s, 10999u, true, false, false) == 0u);

  /* The period repeats. */
  CHECK(LedStatus_NextChangeMs(&s, 10999u) == 1u);
  CHECK(LedStatus_Poll(&s, 11000u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);
  CHECK(LedStatus_Poll(&s, 20000u, true, false, false) == 0u);
  CHECK(LedStatus_Poll(&s, 21000u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  return 0;
}

static int test_busy_defers(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);
  CHECK(LedStatus_Poll(&s, 0u, true, false, false) == LED_STATUS_JOIN_FLASHES);

  /* A running pattern (beacon or status) must never be cut. */
  CHECK(LedStatus_Poll(&s, 5000u, true, false, true) == 0u);
  CHECK(LedStatus_Poll(&s, 10000u, true, false, true) == 0u);

  /* As soon as it ends, the due pattern starts. */
  CHECK(LedStatus_Poll(&s, 10200u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  return 0;
}

static int test_join_clears(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);
  CHECK(LedStatus_Poll(&s, 0u, true, false, false) == LED_STATUS_JOIN_FLASHES);

  /* JOINED: no further patterns. */
  CHECK(LedStatus_Poll(&s, 5000u, false, false, false) == 0u);
  CHECK(LedStatus_IsArmed(&s) == false);
  CHECK(LedStatus_NextChangeMs(&s, 5000u) == 0u);
  CHECK(LedStatus_Poll(&s, 20000u, false, false, false) == 0u);

  /* A new failure fires immediately again, not one period later. */
  CHECK(LedStatus_Poll(&s, 20001u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  return 0;
}

static int test_emergency_priority(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);

  /* Both conditions: emergency wins. */
  CHECK(LedStatus_Poll(&s, 0u, true, true, false) ==
        LED_STATUS_EMERGENCY_FLASHES);
  CHECK(LedStatus_Poll(&s, 59999u, true, true, false) == 0u);
  CHECK(LedStatus_Poll(&s, 60000u, true, true, false) ==
        LED_STATUS_EMERGENCY_FLASHES);

  /* Emergency clears while the join is still failing: switch at once. */
  CHECK(LedStatus_Poll(&s, 60100u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  /* And back to emergency without waiting for the join period. */
  CHECK(LedStatus_Poll(&s, 60200u, true, true, false) ==
        LED_STATUS_EMERGENCY_FLASHES);

  /* Both clear. */
  CHECK(LedStatus_Poll(&s, 70000u, false, false, false) == 0u);
  CHECK(LedStatus_IsArmed(&s) == false);

  return 0;
}

static int test_change_while_busy(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);
  CHECK(LedStatus_Poll(&s, 0u, true, false, false) == LED_STATUS_JOIN_FLASHES);

  /* Emergency appears while the join burst is still flashing: remember it,
   * but do not start until the LED is free. */
  CHECK(LedStatus_Poll(&s, 2000u, true, true, true) == 0u);
  CHECK(LedStatus_NextChangeMs(&s, 2000u) == 0u);

  /* Free again: the emergency bursts at once, not 60 s later. */
  CHECK(LedStatus_Poll(&s, 3000u, true, true, false) ==
        LED_STATUS_EMERGENCY_FLASHES);

  return 0;
}

static int test_tick_wrap(void)
{
  led_status_t s;
  const uint32_t start = 0xFFFFF000u;

  LedStatus_Init(&s, start);
  CHECK(LedStatus_Poll(&s, start, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  /* start + 10 000 ms wraps past zero to 5904. */
  CHECK(LedStatus_NextChangeMs(&s, start) == LED_STATUS_JOIN_PERIOD_MS);
  CHECK(LedStatus_Poll(&s, 5903u, true, false, false) == 0u);
  CHECK(LedStatus_Poll(&s, 5904u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  return 0;
}

static int test_beacon_hold_off(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);

  /* A beacon starts at 1000 ms and runs 350 ms; the quiet window lasts one
   * second more. A condition that appears inside it must wait. */
  LedStatus_HoldOff(&s, 1000u, 350u + LED_STATUS_BEACON_GAP_MS);

  CHECK(LedStatus_Poll(&s, 1000u, false, true, false) == 0u);
  CHECK(LedStatus_NextChangeMs(&s, 1000u) ==
        350u + LED_STATUS_BEACON_GAP_MS);
  CHECK(LedStatus_Poll(&s, 2349u, false, true, false) == 0u);
  CHECK(LedStatus_Poll(&s, 2350u, false, true, false) ==
        LED_STATUS_EMERGENCY_FLASHES);

  return 0;
}

static int test_hold_off_keeps_longer_wait(void)
{
  led_status_t s;

  LedStatus_Init(&s, 0u);
  CHECK(LedStatus_Poll(&s, 0u, true, false, false) == LED_STATUS_JOIN_FLASHES);

  /* The next repeat is at 10 000; a short beacon hold must not pull it in. */
  LedStatus_HoldOff(&s, 500u, 1000u);
  CHECK(LedStatus_NextChangeMs(&s, 500u) == LED_STATUS_JOIN_PERIOD_MS - 500u);
  CHECK(LedStatus_Poll(&s, 9499u, true, false, false) == 0u);
  CHECK(LedStatus_Poll(&s, 10000u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  /* A long hold is the later bound and delays the repeat. */
  LedStatus_HoldOff(&s, 10100u, 15000u); /* until 25 100 */
  CHECK(LedStatus_NextChangeMs(&s, 10100u) == 15000u);
  CHECK(LedStatus_Poll(&s, 25099u, true, false, false) == 0u);
  CHECK(LedStatus_Poll(&s, 25100u, true, false, false) ==
        LED_STATUS_JOIN_FLASHES);

  return 0;
}

static int test_null(void)
{
  led_status_t s;

  LedStatus_Init(NULL, 0u);
  CHECK(LedStatus_Poll(NULL, 0u, true, true, false) == 0u);
  CHECK(LedStatus_IsArmed(NULL) == false);
  CHECK(LedStatus_NextChangeMs(NULL, 0u) == 0u);

  LedStatus_Init(&s, 0u);
  CHECK(LedStatus_IsArmed(&s) == false);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_init();
  failures += test_join_pattern();
  failures += test_busy_defers();
  failures += test_join_clears();
  failures += test_emergency_priority();
  failures += test_change_while_busy();
  failures += test_beacon_hold_off();
  failures += test_hold_off_keeps_longer_wait();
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
