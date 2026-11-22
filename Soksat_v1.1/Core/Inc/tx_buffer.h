/*
 * tx_buffer.h
 *
 * Local store for uplink payloads that failed to transmit.
 *
 * When a transmission is dropped (modem rejected the request, or the radio
 * reported TXDONE_NOT_SENT), the 14-byte payload is tagged with the failure
 * reason and kept in a small RAM ring buffer instead of being lost. The
 * backend can correlate gaps in the uplink counter with packets parked here.
 *
 * The buffer is deliberately bounded: a prolonged outage cannot exhaust RAM.
 * Once full, the oldest entry is discarded and an overflow counter is
 * incremented, so data loss is measurable rather than silent.
 *
 * Pure state + memcpy: no modem or hardware dependency, host-testable.
 */

#ifndef TX_BUFFER_H
#define TX_BUFFER_H

#include <stdint.h>
#include <stdbool.h>
#include "data_packet.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Largest payload the buffer accepts: one full motion frame. */
#define TX_BUFFER_PAYLOAD_MAX       DATA_PACKET_SIZE_MOTION

/** Number of dropped packets retained in RAM (4 x 22 bytes = 88 bytes). */
#define TX_BUFFER_CAPACITY          4u

/** Why a payload ended up in the buffer. */
typedef enum
{
  TX_DROP_REASON_REJECTED = 1,  /**< request_uplink() refused synchronously */
  TX_DROP_REASON_NOT_SENT = 2,  /**< accepted but radio reported NOT_SENT  */
} tx_drop_reason_t;

/** One stored packet plus its tags. */
typedef struct
{
  uint8_t  payload[TX_BUFFER_PAYLOAD_MAX]; /**< exact bytes that were attempted   */
  uint8_t  length;                    /**< payload length (typed frame) */
  uint8_t  reason;                    /**< tx_drop_reason_t                  */
  uint8_t  attempt;                   /**< failure attempt number at drop    */
  uint8_t  id;                        /**< frame counter byte from payload   */
} tx_buffer_entry_t;

/** Ring buffer state. */
typedef struct
{
  tx_buffer_entry_t entries[TX_BUFFER_CAPACITY];
  uint8_t  head;        /**< index of oldest entry      */
  uint8_t  count;       /**< number of stored entries   */
  uint32_t stored;      /**< total ever stored          */
  uint32_t overflow;    /**< dropped because buffer full */
} tx_buffer_t;

/**
 * @brief Reset the buffer to empty.
 */
void TxBuffer_Init(tx_buffer_t *b);

/**
 * @brief Store a failed payload.
 *
 * When the buffer is full the oldest entry is recycled and the overflow
 * counter incremented; the call still returns true because the newest
 * packet is the one most likely to still be useful.
 *
 * @param[in,out] b       buffer state
 * @param[in]     payload payload bytes (typed frame)
 * @param[in]     length  payload length
 * @param[in]     reason  tx_drop_reason_t
 * @param[in]     attempt failure attempt number
 *
 * @return true if stored, false only on invalid arguments.
 */
bool TxBuffer_Store(tx_buffer_t *b, const uint8_t *payload, uint8_t length,
                    uint8_t reason, uint8_t attempt);

/**
 * @brief Copy the oldest stored entry without removing it.
 *
 * @return true if an entry was returned.
 */
bool TxBuffer_PeekOldest(const tx_buffer_t *b, tx_buffer_entry_t *out);

/**
 * @brief Remove the oldest stored entry.
 *
 * @return true if an entry was removed.
 */
bool TxBuffer_PopOldest(tx_buffer_t *b, tx_buffer_entry_t *out);

/** @return number of entries currently stored. */
uint8_t TxBuffer_Count(const tx_buffer_t *b);

/** @return total entries stored over the lifetime of the buffer. */
uint32_t TxBuffer_GetStored(const tx_buffer_t *b);

/** @return number of packets lost because the buffer was full. */
uint32_t TxBuffer_GetOverflow(const tx_buffer_t *b);

/** @return true when no entries are stored. */
bool TxBuffer_IsEmpty(const tx_buffer_t *b);

#ifdef __cplusplus
}
#endif

#endif /* TX_BUFFER_H */
