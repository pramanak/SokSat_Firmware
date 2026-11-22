/*
 * tx_plan.c
 *
 * Transmission plan. See tx_plan.h for the rules.
 */

#include "tx_plan.h"

#include <string.h>

/* Control-frame periods, seconds. */
#define TX_PLAN_TEMP_PERIOD_S       1800u
#define TX_PLAN_ACTIVITY_PERIOD_S   900u
#define TX_PLAN_STATUS_PERIOD_S     3600u

static int32_t elapsed(uint32_t now, uint32_t then)
{
  return (int32_t)(now - then);
}

/*
 * Jitter one period: uniform in +/-span, where span is 10 % of the period.
 * rand_val is taken modulo the range so any caller value is safe.
 */
static uint32_t jittered_due(uint32_t nominal_ms, uint32_t period_ms,
                             uint32_t rand_val)
{
  uint32_t span = (period_ms * TX_PLAN_JITTER_PCT) / 100u;
  uint32_t r;
  int32_t  offset;

  if (span == 0u)
  {
    return nominal_ms;
  }

  /* rand_val is the 0..999 value the modem HAL returns. Map it onto
   * -span..+span so the whole band is reachable. */
  r      = rand_val % 1000u;
  offset = (int32_t)(((uint64_t)(2u * span) * r) / 999u) - (int32_t)span;

  return (uint32_t)((int32_t)nominal_ms + offset);
}

static void arm(tx_plan_stream_t *s, uint32_t now_ms, uint32_t period_ms,
                uint32_t airtime_ms, uint32_t rand_val)
{
  s->period_ms  = period_ms;
  s->nominal_ms = now_ms + period_ms;
  s->due_ms     = jittered_due(s->nominal_ms, period_ms, rand_val);
  s->airtime_ms = airtime_ms;
}

void TxPlan_Init(tx_plan_t *p, uint32_t now_ms, uint32_t round_period_s,
                 uint32_t rand_val)
{
  uint32_t round_ms;

  if (p == NULL)
  {
    return;
  }

  memset(p, 0, sizeof(*p));
  round_ms = round_period_s * 1000u;

  arm(&p->streams[TX_PLAN_MOTION], now_ms, round_ms,
      TX_PLAN_AIRTIME_MOTION_MS, rand_val);
  arm(&p->streams[TX_PLAN_TEMP], now_ms, TX_PLAN_TEMP_PERIOD_S * 1000u,
      TX_PLAN_AIRTIME_SMALL_MS, rand_val + 1u);
  arm(&p->streams[TX_PLAN_ACTIVITY], now_ms,
      TX_PLAN_ACTIVITY_PERIOD_S * 1000u, TX_PLAN_AIRTIME_SMALL_MS,
      rand_val + 2u);
  arm(&p->streams[TX_PLAN_STATUS], now_ms, TX_PLAN_STATUS_PERIOD_S * 1000u,
      TX_PLAN_AIRTIME_SMALL_MS, rand_val + 3u);

  p->last_tx_ms      = now_ms - TX_PLAN_GUARD_MS;
  p->window_start_ms = now_ms;
  p->used_ms         = 0u;
  p->guard_ms        = TX_PLAN_GUARD_MS;
  p->budget_ms       = TX_PLAN_BUDGET_MS;
  p->initialised     = true;
}

void TxPlan_SetGuard(tx_plan_t *p, uint32_t guard_ms)
{
  if (p == NULL)
  {
    return;
  }

  p->guard_ms = guard_ms;
}

void TxPlan_SetBudget(tx_plan_t *p, uint32_t budget_ms)
{
  if (p == NULL)
  {
    return;
  }

  p->budget_ms = budget_ms;
}

void TxPlan_SetPeriod(tx_plan_t *p, uint32_t now_ms, uint32_t round_period_s,
                      uint32_t rand_val)
{
  if ((p == NULL) || (p->initialised == false))
  {
    return;
  }

  if (round_period_s == 0u)
  {
    /* Disable the motion stream (IMU off in low-power/emergency). */
    p->streams[TX_PLAN_MOTION].period_ms = 0u;
    p->streams[TX_PLAN_MOTION].due_ms    = 0u;
    return;
  }

  arm(&p->streams[TX_PLAN_MOTION], now_ms, round_period_s * 1000u,
      TX_PLAN_AIRTIME_MOTION_MS, rand_val);
}

int8_t TxPlan_Next(const tx_plan_t *p)
{
  int8_t  best = -1;
  uint8_t i;

  if ((p == NULL) || (p->initialised == false))
  {
    return -1;
  }

  for (i = 0u; i < TX_PLAN_SLOT_COUNT; i++)
  {
    /* period_ms == 0 disables a stream (e.g. the IMU is off). */
    if (p->streams[i].period_ms == 0u)
    {
      continue;
    }

    if ((best < 0) ||
        (elapsed(p->streams[i].due_ms, p->streams[(uint8_t)best].due_ms) < 0))
    {
      best = (int8_t)i;
    }
  }

  return best;
}

static void roll_window(const tx_plan_t *p, uint32_t now_ms,
                        uint32_t *used_ms, uint32_t *window_start_ms);

uint32_t TxPlan_DelayMs(const tx_plan_t *p, uint32_t now_ms)
{
  uint32_t due;
  uint32_t guard_at;
  uint32_t used;
  uint32_t start;
  uint32_t ready;
  int8_t   slot;

  if ((p == NULL) || (p->initialised == false))
  {
    return TX_PLAN_GUARD_MS;
  }

  slot = TxPlan_Next(p);
  if (slot < 0)
  {
    return p->guard_ms;
  }

  due      = p->streams[(uint8_t)slot].due_ms;
  guard_at = p->last_tx_ms + p->guard_ms;

  if (elapsed(guard_at, due) > 0)
  {
    due = guard_at;
  }

  /* If the hourly budget cannot pay for this frame, the earliest it can go
   * is the end of the window; sleeping straight there avoids waking every
   * guard period while the budget is spent. */
  used  = p->used_ms;
  start = p->window_start_ms;
  roll_window(p, now_ms, &used, &start);
  if ((used + p->streams[(uint8_t)slot].airtime_ms) > p->budget_ms)
  {
    uint32_t reset_at = start + TX_PLAN_WINDOW_MS;

    if (elapsed(reset_at, due) > 0)
    {
      due = reset_at;
    }
  }

  ready = due;

  if (elapsed(ready, now_ms) > 0)
  {
    return 0u;
  }

  return (uint32_t)(ready - now_ms);
}

static void roll_window(const tx_plan_t *p, uint32_t now_ms,
                        uint32_t *used_ms, uint32_t *window_start_ms)
{
  if (elapsed(now_ms, p->window_start_ms) >= (int32_t)TX_PLAN_WINDOW_MS)
  {
    *used_ms         = 0u;
    *window_start_ms = now_ms;
  }
}

bool TxPlan_CanSend(const tx_plan_t *p, uint32_t now_ms,
                    uint32_t airtime_ms)
{
  uint32_t used;
  uint32_t start;

  if ((p == NULL) || (p->initialised == false))
  {
    return false;
  }

  if (elapsed(now_ms, p->last_tx_ms) < (int32_t)p->guard_ms)
  {
    return false;
  }

  used  = p->used_ms;
  start = p->window_start_ms;
  roll_window(p, now_ms, &used, &start);

  return (used + airtime_ms) <= p->budget_ms;
}

void TxPlan_OnSent(tx_plan_t *p, uint8_t slot, uint32_t now_ms,
                   uint32_t airtime_ms, uint32_t rand_val)
{
  tx_plan_stream_t *s;

  if ((p == NULL) || (p->initialised == false) ||
      (slot >= TX_PLAN_SLOT_COUNT))
  {
    return;
  }

  roll_window(p, now_ms, &p->used_ms, &p->window_start_ms);

  p->used_ms    += airtime_ms;
  p->last_tx_ms  = now_ms;

  s = &p->streams[slot];

  if (s->period_ms == 0u)
  {
    return;
  }

  /* Advance from the nominal slot, never from the actual time, so the
   * long-run rate stays exact even when a frame slips or is deferred. */
  s->nominal_ms += s->period_ms;
  if (elapsed(s->nominal_ms, now_ms) < 0)
  {
    /* Missed more than one period (radio busy, duty, reboot): resync. */
    s->nominal_ms = now_ms + s->period_ms;
  }
  s->due_ms = jittered_due(s->nominal_ms, s->period_ms, rand_val);
}

uint32_t TxPlan_UsedMs(const tx_plan_t *p, uint32_t now_ms)
{
  uint32_t used;
  uint32_t start;

  if ((p == NULL) || (p->initialised == false))
  {
    return 0u;
  }

  used  = p->used_ms;
  start = p->window_start_ms;
  roll_window(p, now_ms, &used, &start);
  return used;
}

bool TxPlan_DutyExhausted(const tx_plan_t *p, uint32_t now_ms)
{
  return TxPlan_UsedMs(p, now_ms) >= p->budget_ms;
}

uint32_t TxPlan_AirtimeMs(uint8_t slot)
{
  return (slot == TX_PLAN_MOTION) ? TX_PLAN_AIRTIME_MOTION_MS
                                  : TX_PLAN_AIRTIME_SMALL_MS;
}
