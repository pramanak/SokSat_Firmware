/*
 * test_power_state.c
 *
 * Host test for the power-state policy and persistence logic.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror -DPOWER_STATE_HOST_TEST \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/power_state.c tests/test_power_state.c \
 *       -o /tmp/test_power_state
 *   /tmp/test_power_state
 */

#include <stdint.h>
#include <stdio.h>

#include "power_state.h"

uint32_t PowerState_TestTick;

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

static int test_defaults(void)
{
  PowerState_Init();

  CHECK(PowerState_Get() == POWER_STATE_ACTIVE);
  CHECK(PowerState_GetPeriod() == 60u);
  CHECK(PowerState_UseImu() == true);
  CHECK(PowerState_IsDirty() == false);

  CHECK(PowerState_IsValid(0u) == true);
  CHECK(PowerState_IsValid(1u) == true);
  CHECK(PowerState_IsValid(2u) == true);
  CHECK(PowerState_IsValid(3u) == false);

  return 0;
}

static int test_transitions(void)
{
  PowerState_Init();

  CHECK(PowerState_Set(POWER_STATE_LOW_POWER) == true);
  CHECK(PowerState_Get() == POWER_STATE_LOW_POWER);
  CHECK(PowerState_GetPeriod() == 900u);
  CHECK(PowerState_UseImu() == false);

  CHECK(PowerState_Set(POWER_STATE_EMERGENCY) == true);
  CHECK(PowerState_Get() == POWER_STATE_EMERGENCY);
  CHECK(PowerState_GetPeriod() == 3600u);
  CHECK(PowerState_UseImu() == false);

  CHECK(PowerState_Set(POWER_STATE_ACTIVE) == true);
  CHECK(PowerState_Get() == POWER_STATE_ACTIVE);
  CHECK(PowerState_GetPeriod() == 60u);
  CHECK(PowerState_UseImu() == true);

  CHECK(PowerState_Set(3u) == false);
  CHECK(PowerState_Get() == POWER_STATE_ACTIVE);

  return 0;
}

static int test_persist_once(void)
{
  PowerState_Init();
  PowerState_TestTick = 0u;

  CHECK(PowerState_Set(POWER_STATE_LOW_POWER) == true);
  CHECK(PowerState_IsDirty() == true);
  CHECK(PowerState_Process() == false); /* less than one second elapsed */

  PowerState_TestTick = 1000u;
  CHECK(PowerState_Process() == true);
  CHECK(PowerState_IsDirty() == false);
  CHECK(PowerState_Process() == false); /* nothing left to write */

  /* Setting the same state again must not schedule another erase cycle. */
  CHECK(PowerState_Set(POWER_STATE_LOW_POWER) == true);
  CHECK(PowerState_IsDirty() == false);
  CHECK(PowerState_Process() == false);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_defaults();
  failures += test_transitions();
  failures += test_persist_once();

  if (failures == 0)
  {
    printf("PASS: %u power state checks\n", g_checks);
  }
  else
  {
    printf("FAILED: %d case(s)\n", failures);
  }

  return failures;
}
