/*
 * tx_plan.h
 *
 * Transmission plan: four independent frame streams sharing one radio.
 *
 *   motion    60 s nominal, one 17-row batch per slot
 *   temp      30 min
 *   activity  15 min
 *   status    60 min
 *
 * The plan only decides *when* a frame may go out. It guarantees:
 *
 *   - at least TX_PLAN_GUARD_MS after the previous transmission, so RX1
 *     (1 s) and RX2 (2 s) are never cut into;
 *   - no more than TX_PLAN_BUDGET_MS of airtime per rolling hour (1 % of
 *     AS923), so the MAC never has to reject a scheduled frame;
 *   - jitter of +/-TX_PLAN_JITTER_PCT on every period, applied to the
 *     nominal slot so the long-run rate does not drift.
 *
 * The module is pure state: the caller supplies the clock and the random
 * value, which keeps the scheduler host-testable on a simulated day.
 */

#ifndef TX_PLAN_H
#define TX_PLAN_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Number of frame streams. */
#define TX_PLAN_SLOT_COUNT          4u

/** Minimum spacing between two transmissions, ms (RX1 + RX2). */
#define TX_PLAN_GUARD_MS            3000u

/** Duty-cycle window: one hour. */
#define TX_PLAN_WINDOW_MS           3600000u

/** 1 % of TX_PLAN_WINDOW_MS, in milliseconds. */
#define TX_PLAN_BUDGET_MS           36000u

/** Jitter applied to every interval, in percent. */
#define TX_PLAN_JITTER_PCT          10u

/** Airtime of one full motion frame at SF7, ms (213 B, 226 B PHY). */
#define TX_PLAN_AIRTIME_MOTION_MS   359u

/** Airtime of a 14-16 byte control frame at SF7, ms. */
#define TX_PLAN_AIRTIME_SMALL_MS    67u

/** Stream identifiers; also the transmission priority order. */
typedef enum
{
  TX_PLAN_MOTION = 0,
  TX_PLAN_TEMP,
  TX_PLAN_ACTIVITY,
  TX_PLAN_STATUS
} tx_plan_slot_t;

typedef struct
{
  uint32_t period_ms;
  uint32_t nominal_ms;  /**< next slot without jitter */
  uint32_t due_ms;      /**< next slot with jitter    */
  uint32_t airtime_ms;
} tx_plan_stream_t;

typedef struct
{
  tx_plan_stream_t streams[TX_PLAN_SLOT_COUNT];
  uint32_t last_tx_ms;
  uint32_t used_ms;        /**< airtime charged this window */
  uint32_t window_start_ms;
  uint32_t guard_ms;       /**< minimum spacing, default TX_PLAN_GUARD_MS */
  uint32_t budget_ms;      /**< hourly airtime cap, default TX_PLAN_BUDGET_MS */
  bool     initialised;
} tx_plan_t;

/**
 * @brief Arm every stream.
 *
 * @param[in,out] p              plan state
 * @param[in]     now_ms         current clock
 * @param[in]     round_period_s motion period in seconds (state-dependent)
 * @param[in]     rand_val       0..999, used for the initial jitter
 */
void TxPlan_Init(tx_plan_t *p, uint32_t now_ms, uint32_t round_period_s,
                 uint32_t rand_val);

/**
 * @brief Change the motion period when the power state changes.
 *
 * The other streams keep their cadence.
 */
void TxPlan_SetPeriod(tx_plan_t *p, uint32_t now_ms, uint32_t round_period_s,
                      uint32_t rand_val);

/**
 * @brief Override the minimum spacing between transmissions.
 *
 * Default is TX_PLAN_GUARD_MS (3 s, one RX1 + RX2 transaction). Bench
 * builds lower it to run faster than the legal duty cycle.
 */
void TxPlan_SetGuard(tx_plan_t *p, uint32_t guard_ms);

/**
 * @brief Override the hourly airtime cap.
 *
 * Default is TX_PLAN_BUDGET_MS (36 s, 1 % of an hour). A bench build can
 * raise it to the size of the window to disable the cap.
 */
void TxPlan_SetBudget(tx_plan_t *p, uint32_t budget_ms);

/**
 * @brief Index of the stream whose slot is earliest.
 *
 * @return 0..3, or -1 when the plan is not initialised.
 */
int8_t TxPlan_Next(const tx_plan_t *p);

/**
 * @brief Milliseconds until the next transmission is allowed.
 *
 * Combines the earliest due slot with the 3 s guard. Returns 0 when a
 * frame can go now.
 */
uint32_t TxPlan_DelayMs(const tx_plan_t *p, uint32_t now_ms);

/**
 * @brief True when the guard has expired and the airtime budget allows it.
 */
bool TxPlan_CanSend(const tx_plan_t *p, uint32_t now_ms,
                    uint32_t airtime_ms);

/**
 * @brief Account for a transmitted frame and re-arm that stream.
 *
 * @param[in,out] p           plan state
 * @param[in]     slot        0..3
 * @param[in]     now_ms      time of the transmission
 * @param[in]     airtime_ms  airtime charged to the budget
 * @param[in]     rand_val    0..999, used for the next jitter
 */
void TxPlan_OnSent(tx_plan_t *p, uint8_t slot, uint32_t now_ms,
                   uint32_t airtime_ms, uint32_t rand_val);

/** @return airtime charged in the current window. */
uint32_t TxPlan_UsedMs(const tx_plan_t *p, uint32_t now_ms);

/** @return true when the hour's airtime budget is spent. */
bool TxPlan_DutyExhausted(const tx_plan_t *p, uint32_t now_ms);

/** @return the nominal airtime of a slot, ms. */
uint32_t TxPlan_AirtimeMs(uint8_t slot);

#ifdef __cplusplus
}
#endif

#endif /* TX_PLAN_H */
