/*
 * motion_buf.h
 *
 * Ring buffer of the newest 25 Hz IMU samples.
 *
 * The sampler runs continuously: a 40 ms timer pushes one sample at a
 * time, and the buffer keeps the newest 17 (one full motion frame: 680 ms
 * of data). As soon as it is full the frame is sent, so the ring is drained
 * by the radio rather than by a schedule.
 *
 * Samples older than the newest 17 are dropped and counted, so the loss
 * caused by the airtime limit is measurable rather than silent.
 *
 * Pure state, host-testable.
 */

#ifndef MOTION_BUF_H
#define MOTION_BUF_H

#include <stdint.h>

#include "data_packet.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Samples retained: one full motion frame. */
#define MOTION_BUF_CAPACITY   DATA_PACKET_MOTION_MAX_ROWS

typedef struct
{
  data_motion_row_t rows[MOTION_BUF_CAPACITY];
  uint16_t          tick;    /**< tick of the newest sample */
  uint8_t           head;    /**< index of the oldest sample */
  uint8_t           count;   /**< samples currently held */
  uint32_t          dropped; /**< samples overwritten */
} motion_buf_t;

/** @brief Reset to empty; the next push reports @p tick + 1. */
void MotionBuf_Init(motion_buf_t *b, uint16_t tick);

/**
 * @brief Append one sample and advance the tick by one.
 *
 * When the buffer is full the oldest sample is overwritten.
 */
void MotionBuf_Push(motion_buf_t *b, const data_motion_row_t *row);

/**
 * @brief Copy the held samples, oldest first, without removing them.
 *
 * When @p max is smaller than @p count, the newest @p max samples are
 * returned so the frame still ends at the current tick.
 *
 * @return number of rows written to @p out.
 */
uint8_t MotionBuf_Snapshot(const motion_buf_t *b, data_motion_row_t *out,
                           uint8_t max);

/**
 * @brief Drop the held samples, keeping the tick and the drop counter.
 *
 * Used once a frame has been accepted for transmission: the samples were
 * copied out, and the ring then collects the next window.
 */
void MotionBuf_Clear(motion_buf_t *b);

/** @return tick of the newest sample. */
uint16_t MotionBuf_Tick(const motion_buf_t *b);

/** @return samples currently held. */
uint8_t MotionBuf_Count(const motion_buf_t *b);

/** @return total samples overwritten because the buffer was full. */
uint32_t MotionBuf_Dropped(const motion_buf_t *b);

#ifdef __cplusplus
}
#endif

#endif /* MOTION_BUF_H */
