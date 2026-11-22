/*
 * tx_buffer.c
 *
 * RAM ring buffer holding uplink payloads that failed to transmit.
 * See tx_buffer.h for the design rationale.
 */

#include <string.h>
#include "tx_buffer.h"

void TxBuffer_Init(tx_buffer_t *b)
{
  if (b == 0)
  {
    return;
  }

  memset(b, 0, sizeof(*b));
}

bool TxBuffer_Store(tx_buffer_t *b, const uint8_t *payload, uint8_t length,
                    uint8_t reason, uint8_t attempt)
{
  uint8_t slot;
  tx_buffer_entry_t *e;

  if ((b == 0) || (payload == 0) || (length == 0u) ||
      (length > TX_BUFFER_PAYLOAD_MAX))
  {
    return false;
  }

  if (b->count >= TX_BUFFER_CAPACITY)
  {
    /* Full: recycle the oldest slot so the freshest packet survives. */
    slot = b->head;
    b->head = (uint8_t)((b->head + 1u) % TX_BUFFER_CAPACITY);
    b->overflow++;
  }
  else
  {
    slot = (uint8_t)((b->head + b->count) % TX_BUFFER_CAPACITY);
    b->count++;
  }

  e = &b->entries[slot];
  memset(e, 0, sizeof(*e));
  memcpy(e->payload, payload, length);
  e->length  = length;
  e->reason  = reason;
  e->attempt = attempt;
  /* The per-type counter sits at offset 2 of the typed wire format (after
   * the marker and the type byte); copy it out so the backend can correlate
   * a gap in the uplink sequence with this drop. */
  e->id = (length > 2u) ? payload[2] : 0u;

  b->stored++;

  return true;
}

bool TxBuffer_PeekOldest(const tx_buffer_t *b, tx_buffer_entry_t *out)
{
  if ((b == 0) || (out == 0) || (b->count == 0u))
  {
    return false;
  }

  *out = b->entries[b->head];
  return true;
}

bool TxBuffer_PopOldest(tx_buffer_t *b, tx_buffer_entry_t *out)
{
  if (b == 0)
  {
    return false;
  }
  if (b->count == 0u)
  {
    return false;
  }

  if (out != 0)
  {
    *out = b->entries[b->head];
  }

  b->head = (uint8_t)((b->head + 1u) % TX_BUFFER_CAPACITY);
  b->count--;

  return true;
}

uint8_t TxBuffer_Count(const tx_buffer_t *b)
{
  return (b == 0) ? 0u : b->count;
}

uint32_t TxBuffer_GetStored(const tx_buffer_t *b)
{
  return (b == 0) ? 0u : b->stored;
}

uint32_t TxBuffer_GetOverflow(const tx_buffer_t *b)
{
  return (b == 0) ? 0u : b->overflow;
}

bool TxBuffer_IsEmpty(const tx_buffer_t *b)
{
  return (b == 0) ? true : (b->count == 0u);
}
