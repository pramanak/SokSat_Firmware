/*
 * motion_buf.c
 *
 * Ring buffer of the newest 25 Hz IMU samples. See motion_buf.h.
 */

#include "motion_buf.h"

#include <string.h>

void MotionBuf_Init(motion_buf_t *b, uint16_t tick)
{
  if (b == NULL)
  {
    return;
  }

  memset(b, 0, sizeof(*b));
  b->tick = tick;
}

void MotionBuf_Push(motion_buf_t *b, const data_motion_row_t *row)
{
  uint8_t slot;

  if ((b == NULL) || (row == NULL))
  {
    return;
  }

  b->tick++;

  if (b->count < MOTION_BUF_CAPACITY)
  {
    slot = (uint8_t)((b->head + b->count) % MOTION_BUF_CAPACITY);
    b->count++;
  }
  else
  {
    /* Full: overwrite the oldest sample and advance the head. */
    slot = b->head;
    b->head = (uint8_t)((b->head + 1u) % MOTION_BUF_CAPACITY);
    b->dropped++;
  }

  b->rows[slot] = *row;
}

uint8_t MotionBuf_Snapshot(const motion_buf_t *b, data_motion_row_t *out,
                           uint8_t max)
{
  uint8_t take;
  uint8_t skip;
  uint8_t i;

  if ((b == NULL) || (out == NULL) || (max == 0u) || (b->count == 0u))
  {
    return 0u;
  }

  take = (b->count < max) ? b->count : max;
  skip = (uint8_t)(b->count - take);

  for (i = 0u; i < take; i++)
  {
    uint8_t index = (uint8_t)((b->head + skip + i) % MOTION_BUF_CAPACITY);

    out[i] = b->rows[index];
  }

  return take;
}

uint16_t MotionBuf_Tick(const motion_buf_t *b)
{
  return (b == NULL) ? 0u : b->tick;
}

void MotionBuf_Clear(motion_buf_t *b)
{
  if (b == NULL)
  {
    return;
  }

  b->head  = 0u;
  b->count = 0u;
}

uint8_t MotionBuf_Count(const motion_buf_t *b)
{
  return (b == NULL) ? 0u : b->count;
}

uint32_t MotionBuf_Dropped(const motion_buf_t *b)
{
  return (b == NULL) ? 0u : b->dropped;
}
