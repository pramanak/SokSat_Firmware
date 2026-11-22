/*
 * test_motion_buf.c
 *
 * Host tests for the continuous-sampling ring buffer.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/motion_buf.c tests/test_motion_buf.c \
 *       -o /tmp/test_motion_buf
 *   /tmp/test_motion_buf
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "motion_buf.h"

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

static data_motion_row_t row_with(int16_t ax)
{
  data_motion_row_t row;

  memset(&row, 0, sizeof(row));
  row.ax = ax;
  return row;
}

static int test_empty(void)
{
  motion_buf_t b;
  data_motion_row_t out[MOTION_BUF_CAPACITY];

  MotionBuf_Init(&b, 100u);

  CHECK(MotionBuf_Count(&b) == 0u);
  CHECK(MotionBuf_Tick(&b) == 100u);
  CHECK(MotionBuf_Dropped(&b) == 0u);
  CHECK(MotionBuf_Snapshot(&b, out, MOTION_BUF_CAPACITY) == 0u);

  return 0;
}

static int test_ordered(void)
{
  motion_buf_t b;
  data_motion_row_t rows[MOTION_BUF_CAPACITY];
  data_motion_row_t row;
  uint8_t i;

  MotionBuf_Init(&b, 0u);

  for (i = 0u; i < 3u; i++)
  {
    row = row_with((int16_t)(i + 1));
    MotionBuf_Push(&b, &row);
  }

  CHECK(MotionBuf_Count(&b) == 3u);
  CHECK(MotionBuf_Tick(&b) == 3u);
  CHECK(MotionBuf_Snapshot(&b, rows, MOTION_BUF_CAPACITY) == 3u);
  CHECK(rows[0].ax == 1);
  CHECK(rows[1].ax == 2);
  CHECK(rows[2].ax == 3);

  return 0;
}

static int test_drop_oldest(void)
{
  motion_buf_t b;
  data_motion_row_t rows[MOTION_BUF_CAPACITY];
  data_motion_row_t row;
  uint16_t i;

  MotionBuf_Init(&b, 0u);

  for (i = 1u; i <= 20u; i++)
  {
    row = row_with((int16_t)i);
    MotionBuf_Push(&b, &row);
  }

  CHECK(MotionBuf_Count(&b) == MOTION_BUF_CAPACITY);
  CHECK(MotionBuf_Tick(&b) == 20u);
  CHECK(MotionBuf_Dropped(&b) == 3u);
  CHECK(MotionBuf_Snapshot(&b, rows, MOTION_BUF_CAPACITY) ==
        MOTION_BUF_CAPACITY);
  CHECK(rows[0].ax == 4);
  CHECK(rows[MOTION_BUF_CAPACITY - 1u].ax == 20);

  return 0;
}

static int test_snapshot_newest(void)
{
  motion_buf_t b;
  data_motion_row_t rows[5];
  data_motion_row_t row;
  uint16_t i;

  MotionBuf_Init(&b, 0u);

  for (i = 1u; i <= 10u; i++)
  {
    row = row_with((int16_t)i);
    MotionBuf_Push(&b, &row);
  }

  CHECK(MotionBuf_Snapshot(&b, rows, 5u) == 5u);
  CHECK(rows[0].ax == 6);
  CHECK(rows[4].ax == 10);

  return 0;
}

static int test_clear(void)
{
  motion_buf_t b;
  data_motion_row_t rows[MOTION_BUF_CAPACITY];
  data_motion_row_t row;
  uint16_t i;

  MotionBuf_Init(&b, 0u);
  for (i = 1u; i <= MOTION_BUF_CAPACITY; i++)
  {
    row = row_with((int16_t)i);
    MotionBuf_Push(&b, &row);
  }

  /* The frame was accepted: rows leave, tick and drop counter stay. */
  MotionBuf_Clear(&b);
  CHECK(MotionBuf_Count(&b) == 0u);
  CHECK(MotionBuf_Tick(&b) == MOTION_BUF_CAPACITY);
  CHECK(MotionBuf_Dropped(&b) == 0u);
  CHECK(MotionBuf_Snapshot(&b, rows, MOTION_BUF_CAPACITY) == 0u);

  /* New samples continue the tick sequence. */
  row = row_with(99);
  MotionBuf_Push(&b, &row);
  CHECK(MotionBuf_Count(&b) == 1u);
  CHECK(MotionBuf_Tick(&b) == MOTION_BUF_CAPACITY + 1u);
  CHECK(MotionBuf_Snapshot(&b, rows, 1u) == 1u);
  CHECK(rows[0].ax == 99);

  return 0;
}

static int test_null(void)
{
  motion_buf_t b;
  data_motion_row_t row = row_with(1);
  data_motion_row_t out[1];

  MotionBuf_Init(NULL, 0u);
  MotionBuf_Push(NULL, &row);
  MotionBuf_Push(&b, NULL);
  CHECK(MotionBuf_Snapshot(NULL, out, 1u) == 0u);
  CHECK(MotionBuf_Snapshot(&b, NULL, 1u) == 0u);
  CHECK(MotionBuf_Tick(NULL) == 0u);
  CHECK(MotionBuf_Count(NULL) == 0u);
  CHECK(MotionBuf_Dropped(NULL) == 0u);
  MotionBuf_Clear(NULL);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_empty();
  failures += test_ordered();
  failures += test_drop_oldest();
  failures += test_snapshot_newest();
  failures += test_clear();
  failures += test_null();

  if (failures != 0)
  {
    printf("FAILED: %d test(s)\n", failures);
    return 1;
  }

  printf("PASS: %u checks\n", g_checks);
  return 0;
}
