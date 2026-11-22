/*
 * tx_retry.h
 *
 * Failure handling for uplinks.
 *
 * Two failure modes exist:
 *   1. smtc_modem_request_uplink() rejects the request synchronously
 *      (SMTC_MODEM_RC_FAIL / BUSY / ... ) - no TXDONE event follows.
 *   2. The request is accepted but the modem reports TXDONE with
 *      status SMTC_MODEM_EVENT_TXDONE_NOT_SENT (duty cycle, LBT busy, ...).
 *
 * Both funnel into TxRetry_OnFailure(), which returns the backoff delay to
 * arm on the modem alarm.
 *
 * Backoff: exponential for the first TX_RETRY_GROWTH_ATTEMPTS failures
 * (5s, 10s, 20s), then pinned at TX_RETRY_MAX_DELAY_S forever. The device
 * never gives up, but it also never hammers the channel - a failed uplink
 * is frequently caused by duty cycle, so aggressive retrying would make
 * the problem worse.
 *
 * Sharing the alarm with tx_scheduler:
 *   schedule armed  --failure-->  backoff overrides it
 *   backoff fires   --send ok-->  schedule re-armed by caller
 * so a failure temporarily displaces the periodic schedule and the next
 * successful transmission restores it.
 *
 * Pure state + arithmetic: no modem or hardware dependency, unit-testable
 * on the host.
 */

#ifndef TX_RETRY_H
#define TX_RETRY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Number of failures over which the backoff grows exponentially. */
#define TX_RETRY_GROWTH_ATTEMPTS    3u

/** First retry delay, in seconds. */
#define TX_RETRY_BASE_DELAY_S       5u

/** Backoff ceiling, in seconds - also the steady-state retry period. */
#define TX_RETRY_MAX_DELAY_S        20u

/** Attempt counter saturates here (avoids uint8 wrap-around). */
#define TX_RETRY_ATTEMPT_MAX        255u

/**
 * @brief Retry bookkeeping state.
 *
 * Kept as a struct (not a global) so tests can instantiate several and
 * assert on the attempt counter directly.
 */
typedef struct
{
  uint8_t  attempts;       /**< consecutive failures since last success */
  uint32_t last_delay_s;   /**< delay returned by the last failure      */
  bool     pending;        /**< a retry is owed on the next alarm       */
} tx_retry_t;

/**
 * @brief Reset retry state to "no failures, nothing pending".
 */
void TxRetry_Init(tx_retry_t *r);

/**
 * @brief Compute the backoff for a given 1-based attempt number.
 *
 * Pure function - no state touched.
 *
 *   attempt 1 ->  5s
 *   attempt 2 -> 10s
 *   attempt 3 -> 20s
 *   attempt 4 -> 20s  (pinned at max, forever)
 *
 * @param[in] attempt 1-based count of the failure that just happened
 *
 * @return delay in seconds, always in
 *         TX_RETRY_BASE_DELAY_S .. TX_RETRY_MAX_DELAY_S
 */
uint32_t TxRetry_Backoff_s(uint8_t attempt);

/**
 * @brief Record a transmission failure and get the delay to retry after.
 *
 * Increments the attempt counter (saturating), marks a retry as pending
 * and stores the computed backoff.
 *
 * @param[in,out] r  retry state
 *
 * @return delay in seconds to arm the modem alarm with
 */
uint32_t TxRetry_OnFailure(tx_retry_t *r);

/**
 * @brief Record a successful transmission: clears the failure streak.
 *
 * @param[in,out] r  retry state
 */
void TxRetry_OnSuccess(tx_retry_t *r);

/**
 * @brief True while a retry is owed (i.e. the last outcome was a failure).
 */
bool TxRetry_IsPending(const tx_retry_t *r);

/** @return consecutive failure count. */
uint8_t TxRetry_GetAttempts(const tx_retry_t *r);

/** @return delay returned by the most recent TxRetry_OnFailure(). */
uint32_t TxRetry_GetLastDelay(const tx_retry_t *r);

#ifdef __cplusplus
}
#endif

#endif /* TX_RETRY_H */
