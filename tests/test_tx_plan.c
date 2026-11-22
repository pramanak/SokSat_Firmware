/*
 * test_tx_plan.c
 *
 * Host tests for the transmission plan.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/tx_plan.c tests/test_tx_plan.c \
 *       -o /tmp/test_tx_plan
 *   /tmp/test_tx_plan
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tx_plan.h"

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

static int32_t delta(uint32_t now, uint32_t then)
{
  return (int32_t)(now - then);
}

static int test_init(void)
{
  tx_plan_t plan;
  int8_t slot;

  TxPlan_Init(&plan, 1000u, 60u, 500u);

  CHECK(plan.initialised == true);
  CHECK(plan.streams[TX_PLAN_MOTION].period_ms == 60000u);
  CHECK(plan.streams[TX_PLAN_TEMP].period_ms == 1800000u);
  CHECK(plan.streams[TX_PLAN_ACTIVITY].period_ms == 900000u);
  CHECK(plan.streams[TX_PLAN_STATUS].period_ms == 3600000u);

  slot = TxPlan_Next(&plan);
  CHECK(slot == TX_PLAN_MOTION);

  /* The first slot is one period away, within the jitter band. */
  CHECK(plan.streams[TX_PLAN_MOTION].due_ms >= 54000u + 1000u);
  CHECK(plan.streams[TX_PLAN_MOTION].due_ms <= 66000u + 1000u);

  CHECK(TxPlan_AirtimeMs(TX_PLAN_MOTION) == 359u);
  CHECK(TxPlan_AirtimeMs(TX_PLAN_TEMP) == 67u);
  CHECK(TxPlan_AirtimeMs(TX_PLAN_STATUS) == 67u);

  return 0;
}

static int test_jitter_bounds(void)
{
  tx_plan_t plan;

  TxPlan_Init(&plan, 0u, 60u, 0u);
  CHECK(plan.streams[TX_PLAN_MOTION].due_ms == 54000u); /* -10 % */

  TxPlan_Init(&plan, 0u, 60u, 999u);
  CHECK(plan.streams[TX_PLAN_MOTION].due_ms == 66000u); /* +10 % */

  return 0;
}

static int test_guard(void)
{
  tx_plan_t plan;
  uint32_t now = 0u;

  TxPlan_Init(&plan, now, 60u, 500u);

  /* Force the motion slot to be due now, then send it. */
  plan.streams[TX_PLAN_MOTION].due_ms = now;
  CHECK(TxPlan_DelayMs(&plan, now) == 0u);
  CHECK(TxPlan_CanSend(&plan, now, 359u) == true);

  TxPlan_OnSent(&plan, TX_PLAN_MOTION, now, 359u, 500u);

  /* The next slot is one minute away, but the guard is what matters when
   * another stream is due sooner. */
  plan.streams[TX_PLAN_TEMP].due_ms = now + 1u;
  CHECK(TxPlan_DelayMs(&plan, now) == TX_PLAN_GUARD_MS);
  CHECK(TxPlan_CanSend(&plan, now, 67u) == false);
  CHECK(TxPlan_CanSend(&plan, now + TX_PLAN_GUARD_MS, 67u) == true);

  return 0;
}

static int test_duty_budget(void)
{
  tx_plan_t plan;
  uint32_t now = 0u;
  uint32_t i;

  TxPlan_Init(&plan, now, 60u, 500u);

  /* Spend the whole hour's budget in 359 ms frames. */
  for (i = 0u; i < 100u; i++)
  {
    CHECK(TxPlan_CanSend(&plan, now, 359u) == true);
    TxPlan_OnSent(&plan, TX_PLAN_MOTION, now, 359u, 500u);
    now += TX_PLAN_GUARD_MS;
  }

  CHECK(TxPlan_UsedMs(&plan, now) == 100u * 359u);
  CHECK(TxPlan_CanSend(&plan, now, 359u) == false);
  CHECK(TxPlan_DutyExhausted(&plan, now) == false);

  /* The window rolls after an hour. */
  now += TX_PLAN_WINDOW_MS;
  CHECK(TxPlan_UsedMs(&plan, now) == 0u);
  CHECK(TxPlan_CanSend(&plan, now, 359u) == true);

  return 0;
}

static int test_budget_defers_to_window(void)
{
  tx_plan_t plan;
  uint32_t now = 0u;
  uint32_t i;

  TxPlan_Init(&plan, 0u, 60u, 500u);

  for (i = 0u; i < 100u; i++)
  {
    TxPlan_OnSent(&plan, TX_PLAN_MOTION, now, 359u, 500u);
    now += TX_PLAN_GUARD_MS;
  }

  /* A frame is due right now, but the budget is spent: the plan must sleep
   * until the window rolls instead of retrying every guard period. */
  plan.streams[TX_PLAN_MOTION].due_ms = now;
  plan.streams[TX_PLAN_TEMP].due_ms = now + 1000000u;
  plan.streams[TX_PLAN_ACTIVITY].due_ms = now + 1000000u;
  plan.streams[TX_PLAN_STATUS].due_ms = now + 1000000u;
  plan.last_tx_ms = now - TX_PLAN_GUARD_MS;

  CHECK(TxPlan_CanSend(&plan, now, 359u) == false);
  CHECK(TxPlan_DelayMs(&plan, now) ==
        (TX_PLAN_WINDOW_MS - now));

  return 0;
}

static int test_guard_override(void)
{
  tx_plan_t plan;
  uint32_t now = 0u;

  TxPlan_Init(&plan, now, 60u, 500u);
  TxPlan_SetGuard(&plan, 2500u);

  plan.streams[TX_PLAN_MOTION].due_ms = now;
  TxPlan_OnSent(&plan, TX_PLAN_MOTION, now, 359u, 500u);
  plan.streams[TX_PLAN_TEMP].due_ms = now + 100u;

  CHECK(TxPlan_DelayMs(&plan, now) == 2500u);
  CHECK(TxPlan_CanSend(&plan, now, 67u) == false);
  CHECK(TxPlan_CanSend(&plan, now + 2500u, 67u) == true);

  TxPlan_SetGuard(NULL, 1000u);
  TxPlan_SetBudget(NULL, 1000u);

  return 0;
}

static int test_budget_override(void)
{
  tx_plan_t plan;
  uint32_t now = 0u;
  uint32_t i;

  TxPlan_Init(&plan, 0u, 60u, 500u);
  TxPlan_SetBudget(&plan, 3600000u);

  for (i = 0u; i < 200u; i++)
  {
    TxPlan_OnSent(&plan, TX_PLAN_MOTION, now, 359u, 500u);
    now += TX_PLAN_GUARD_MS;
  }

  CHECK(TxPlan_UsedMs(&plan, now) == 200u * 359u);
  CHECK(TxPlan_CanSend(&plan, now, 359u) == true);
  CHECK(TxPlan_DutyExhausted(&plan, now) == false);

  return 0;
}

static int test_disabled_motion(void)
{
  tx_plan_t plan;
  int8_t slot;

  TxPlan_Init(&plan, 0u, 60u, 500u);
  TxPlan_SetPeriod(&plan, 0u, 0u, 500u);

  slot = TxPlan_Next(&plan);
  CHECK(slot != TX_PLAN_MOTION);
  CHECK(plan.streams[TX_PLAN_MOTION].period_ms == 0u);

  /* Re-enabling arms a fresh slot. */
  TxPlan_SetPeriod(&plan, 0u, 60u, 500u);
  CHECK(plan.streams[TX_PLAN_MOTION].period_ms == 60000u);
  CHECK(TxPlan_Next(&plan) == TX_PLAN_MOTION);

  return 0;
}

static int test_tick_wrap(void)
{
  tx_plan_t plan;
  uint32_t start = 0xFFFFF000u;

  TxPlan_Init(&plan, start, 60u, 500u);

  CHECK(TxPlan_DelayMs(&plan, start) > 40000u);
  CHECK(TxPlan_DelayMs(&plan, start) < 70000u);

  TxPlan_OnSent(&plan, TX_PLAN_MOTION, start, 359u, 500u);
  CHECK(delta(plan.streams[TX_PLAN_MOTION].due_ms, start) > 0);

  return 0;
}

/*
 * Simulate a day at 1 s resolution. Every frame must respect the guard,
 * stay inside the hourly budget, and the counts must match the plan.
 */
static int test_simulated_day(void)
{
  tx_plan_t plan;
  uint32_t now = 10000u;
  uint32_t end = now + (24u * 3600u * 1000u);
  uint32_t counts[TX_PLAN_SLOT_COUNT] = { 0u, 0u, 0u, 0u };
  uint32_t last_tx = now;
  uint32_t max_used = 0u;

  TxPlan_Init(&plan, now, 60u, 500u);

  while (delta(end, now) > 0)
  {
    int8_t slot = TxPlan_Next(&plan);

    if ((slot >= 0) && (TxPlan_DelayMs(&plan, now) == 0u) &&
        (TxPlan_CanSend(&plan, now,
                        TxPlan_AirtimeMs((uint8_t)slot)) == true))
    {
      uint32_t used;

      if (counts[0] + counts[1] + counts[2] + counts[3] > 0u)
      {
        CHECK(delta(now, last_tx) >= (int32_t)TX_PLAN_GUARD_MS);
      }

      TxPlan_OnSent(&plan, (uint8_t)slot, now,
                    TxPlan_AirtimeMs((uint8_t)slot), 500u);
      counts[(uint8_t)slot]++;
      last_tx = now;

      used = TxPlan_UsedMs(&plan, now);
      if (used > max_used)
      {
        max_used = used;
      }
    }

    now += 1000u;
  }

  /* One day: 1440 motion, 48 temp, 96 activity, 24 status (+/- 1). */
  CHECK(counts[TX_PLAN_MOTION] >= 1439u);
  CHECK(counts[TX_PLAN_MOTION] <= 1441u);
  CHECK(counts[TX_PLAN_TEMP] >= 47u);
  CHECK(counts[TX_PLAN_TEMP] <= 49u);
  CHECK(counts[TX_PLAN_ACTIVITY] >= 95u);
  CHECK(counts[TX_PLAN_ACTIVITY] <= 97u);
  CHECK(counts[TX_PLAN_STATUS] >= 23u);
  CHECK(counts[TX_PLAN_STATUS] <= 25u);

  CHECK(max_used <= TX_PLAN_BUDGET_MS);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_init();
  failures += test_jitter_bounds();
  failures += test_guard();
  failures += test_duty_budget();
  failures += test_budget_defers_to_window();
  failures += test_guard_override();
  failures += test_budget_override();
  failures += test_disabled_motion();
  failures += test_tick_wrap();
  failures += test_simulated_day();

  if (failures != 0)
  {
    printf("FAILED: %d test(s)\n", failures);
    return 1;
  }

  printf("PASS: %u checks\n", g_checks);
  return 0;
}
