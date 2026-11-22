/*
 * tx_retry.c
 *
 * Exponential-backoff retry bookkeeping for failed uplinks.
 * See tx_retry.h for the design rationale.
 *
 * Contains only deterministic arithmetic so it can be unit-tested on the
 * host alongside tx_scheduler.c.
 */

#include "tx_retry.h"

void TxRetry_Init(tx_retry_t *r)
{
  if (r == 0)
  {
    return;
  }

  r->attempts      = 0;
  r->last_delay_s  = 0;
  r->pending       = false;
}

uint32_t TxRetry_Backoff_s(uint8_t attempt)
{
  uint32_t delay;
  uint8_t  shift;

  if (attempt == 0u)
  {
    attempt = 1u;
  }

  /* delay = BASE * 2^(attempt-1), saturating at MAX.
   *
   * The shift count is bounded first: attempt is uint8 so attempt-1 can be
   * up to 254, and shifting a uint32 by >= 32 is undefined behaviour in C.
   * Anything past the growth window is already at the cap anyway. */
  if (attempt > TX_RETRY_GROWTH_ATTEMPTS)
  {
    return TX_RETRY_MAX_DELAY_S;
  }

  shift = (uint8_t)(attempt - 1u);
  delay = (uint32_t)TX_RETRY_BASE_DELAY_S << shift;

  if (delay > TX_RETRY_MAX_DELAY_S)
  {
    delay = TX_RETRY_MAX_DELAY_S;
  }

  return delay;
}

uint32_t TxRetry_OnFailure(tx_retry_t *r)
{
  if (r == 0)
  {
    return TX_RETRY_BASE_DELAY_S;
  }

  if (r->attempts < TX_RETRY_ATTEMPT_MAX)
  {
    r->attempts++;
  }

  r->last_delay_s = TxRetry_Backoff_s(r->attempts);
  r->pending      = true;

  return r->last_delay_s;
}

void TxRetry_OnSuccess(tx_retry_t *r)
{
  if (r == 0)
  {
    return;
  }

  r->attempts     = 0;
  r->last_delay_s = 0;
  r->pending      = false;
}

bool TxRetry_IsPending(const tx_retry_t *r)
{
  return (r == 0) ? false : r->pending;
}

uint8_t TxRetry_GetAttempts(const tx_retry_t *r)
{
  return (r == 0) ? 0u : r->attempts;
}

uint32_t TxRetry_GetLastDelay(const tx_retry_t *r)
{
  return (r == 0) ? 0u : r->last_delay_s;
}
