/*
 * test_data_packet.c
 *
 * Host tests for the typed collar uplink encoder.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/data_packet.c tests/test_data_packet.c \
 *       -o /tmp/test_data_packet
 *   /tmp/test_data_packet
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "data_packet.h"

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

#define TIMESTAMP 0x6AFC41C0u /* 2026-11-17 12:00:00 UTC */

static void fill_rows(data_motion_row_t *rows, uint8_t count)
{
  uint8_t i;

  for (i = 0u; i < count; i++)
  {
    rows[i].ax = 0;
    rows[i].ay = 0;
    rows[i].az = 0;
    rows[i].gx = 0;
    rows[i].gy = 0;
    rows[i].gz = 0;
  }
}

static int test_temp_frame(void)
{
  const uint8_t expected[DATA_PACKET_SIZE_TEMP] = {
    0xA5, 0x01, 0x05, 0x05, 0x6A, 0xFC, 0x41, 0xC0,
    0x09, 0xE6, 0xFB, 0x2E, 0x0F, 0x34
  };
  data_packet_temp_t frame;
  uint8_t buf[DATA_PACKET_SIZE_TEMP];

  memset(&frame, 0, sizeof(frame));
  frame.counter = 5u;
  frame.flags = DATA_PACKET_FLAG_TIME_VALID | DATA_PACKET_FLAG_TEMP_OK;
  frame.timestamp = TIMESTAMP;
  frame.ambient_celsius = 25.34;
  frame.object_celsius = -12.34;
  frame.battery_mv = 3892u;

  CHECK(DataPacket_PackTemp(buf, &frame) == DATA_PACKET_SIZE_TEMP);
  CHECK(memcmp(buf, expected, sizeof(expected)) == 0);
  CHECK(DataPacket_Type(buf, sizeof(buf)) == DATA_PACKET_TYPE_TEMP);

  /* Rounding: half away from zero. 25.335 -> 2534, -12.345 -> -1235. */
  frame.ambient_celsius = 25.335;
  frame.object_celsius = -12.345;
  CHECK(DataPacket_PackTemp(buf, &frame) == DATA_PACKET_SIZE_TEMP);
  CHECK(buf[8] == 0x09u && buf[9] == 0xE6u);
  CHECK(buf[10] == 0xFBu && buf[11] == 0x2Du);

  /* Clamping must not wrap. */
  frame.ambient_celsius = 400.0;
  frame.object_celsius = -400.0;
  CHECK(DataPacket_PackTemp(buf, &frame) == DATA_PACKET_SIZE_TEMP);
  CHECK(buf[8] == 0x7Fu && buf[9] == 0xFFu);
  CHECK(buf[10] == 0x80u && buf[11] == 0x00u);

  CHECK(DataPacket_PackTemp(NULL, &frame) == 0u);
  CHECK(DataPacket_PackTemp(buf, NULL) == 0u);

  return 0;
}

static int test_motion_frame(void)
{
  const uint8_t expected[33] = {
    0xA5, 0x02, 0x07, 0x6A, 0xFC, 0x41, 0xC0, 0x12, 0x34,
    0x00, 0x01, 0xFF, 0xFF, 0x40, 0x00, 0x00, 0x83, 0xFF, 0x7D,
    0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x83
  };
  data_motion_row_t rows[DATA_PACKET_MOTION_MAX_ROWS];
  data_packet_motion_t frame;
  uint8_t buf[DATA_PACKET_SIZE_MOTION];

  fill_rows(rows, DATA_PACKET_MOTION_MAX_ROWS);
  rows[0].ax = 1;
  rows[0].ay = -1;
  rows[0].az = 16384;
  rows[0].gx = 131;
  rows[0].gy = -131;
  rows[1].gz = 131;

  frame.counter = 7u;
  frame.timestamp = TIMESTAMP;
  frame.tick = 0x1234u;
  frame.rows = rows;
  frame.count = 2u;

  CHECK(DataPacket_PackMotion(buf, &frame) == 33u);
  CHECK(memcmp(buf, expected, sizeof(expected)) == 0);
  CHECK(DataPacket_Type(buf, 33u) == DATA_PACKET_TYPE_MOTION);

  /* A full batch is 9 + 12 * 17 = 213 bytes. */
  frame.count = DATA_PACKET_MOTION_MAX_ROWS;
  CHECK(DataPacket_PackMotion(buf, &frame) == DATA_PACKET_SIZE_MOTION);
  CHECK(DATA_PACKET_SIZE_MOTION == 213u);
  CHECK(DataPacket_Type(buf, DATA_PACKET_SIZE_MOTION) ==
        DATA_PACKET_TYPE_MOTION);

  /* Row ticks count down from the transmitted one and wrap. */
  CHECK(DataPacket_RowTick(0x1234u, 2u, 0u) == 0x1233u);
  CHECK(DataPacket_RowTick(0x1234u, 2u, 1u) == 0x1234u);
  CHECK(DataPacket_RowTick(1u, 3u, 0u) == 0xFFFFu);
  CHECK(DataPacket_RowTick(1u, 3u, 2u) == 1u);

  /* Malformed batches are rejected. */
  frame.count = 0u;
  CHECK(DataPacket_PackMotion(buf, &frame) == 0u);
  frame.count = DATA_PACKET_MOTION_MAX_ROWS + 1u;
  CHECK(DataPacket_PackMotion(buf, &frame) == 0u);
  CHECK(DataPacket_PackMotion(NULL, &frame) == 0u);
  CHECK(DataPacket_PackMotion(buf, NULL) == 0u);

  frame.count = 2u;
  frame.rows = NULL;
  CHECK(DataPacket_PackMotion(buf, &frame) == 0u);

  return 0;
}

static int test_activity_frame(void)
{
  const uint8_t expected[DATA_PACKET_SIZE_ACTIVITY] = {
    0xA5, 0x03, 0x03, 0x01, 0x6A, 0xFC, 0x41, 0xC0,
    0x3C, 0x2A, 0x04, 0xD2, 0x07, 0x05
  };
  data_packet_activity_t frame;
  uint8_t buf[DATA_PACKET_SIZE_ACTIVITY];

  memset(&frame, 0, sizeof(frame));
  frame.counter = 3u;
  frame.flags = DATA_PACKET_FLAG_TIME_VALID;
  frame.timestamp = TIMESTAMP;
  frame.head_down_pct = 60u;
  frame.activity_index = 42u;
  frame.steps = 1234u;
  frame.bouts = 7u;
  frame.vibration = 5u;

  CHECK(DataPacket_PackActivity(buf, &frame) == DATA_PACKET_SIZE_ACTIVITY);
  CHECK(memcmp(buf, expected, sizeof(expected)) == 0);
  CHECK(DataPacket_Type(buf, sizeof(buf)) == DATA_PACKET_TYPE_ACTIVITY);

  /* A percentage above 100 is clamped, not wrapped. */
  frame.head_down_pct = 250u;
  CHECK(DataPacket_PackActivity(buf, &frame) == DATA_PACKET_SIZE_ACTIVITY);
  CHECK(buf[8] == 100u);

  CHECK(DataPacket_PackActivity(NULL, &frame) == 0u);
  CHECK(DataPacket_PackActivity(buf, NULL) == 0u);

  return 0;
}

static int test_status_frame(void)
{
  const uint8_t expected[DATA_PACKET_SIZE_STATUS] = {
    0xA5, 0x04, 0x09, 0x09, 0x6A, 0xFC, 0x41, 0xC0,
    0x04, 0xD2, 0xA9, 0xF4, 0x00, 0x03, 0x02, 0x45
  };
  data_packet_status_t frame;
  uint8_t buf[DATA_PACKET_SIZE_STATUS];

  memset(&frame, 0, sizeof(frame));
  frame.counter = 9u;
  frame.flags = DATA_PACKET_FLAG_TIME_VALID | DATA_PACKET_FLAG_BACKLOG;
  frame.timestamp = TIMESTAMP;
  frame.uptime_min = 1234u;
  frame.rssi_dbm = -87;
  frame.snr_quarter_db = -12; /* -3.0 dB */
  frame.dropped = 3u;
  frame.retries = 2u;
  frame.power_state = 1u;
  frame.backlog = 17u;

  CHECK(DataPacket_PackStatus(buf, &frame) == DATA_PACKET_SIZE_STATUS);
  CHECK(memcmp(buf, expected, sizeof(expected)) == 0);
  CHECK(DataPacket_Type(buf, sizeof(buf)) == DATA_PACKET_TYPE_STATUS);

  /* The state and backlog share the last byte. */
  CHECK((buf[15] & DATA_PACKET_STATUS_STATE_MASK) == 1u);
  CHECK((buf[15] >> DATA_PACKET_STATUS_BACKLOG_SHIFT) == 17u);

  /* A backlog above 63 is clamped. */
  frame.backlog = 200u;
  CHECK(DataPacket_PackStatus(buf, &frame) == DATA_PACKET_SIZE_STATUS);
  CHECK((buf[15] >> DATA_PACKET_STATUS_BACKLOG_SHIFT) == 63u);

  CHECK(DataPacket_PackStatus(NULL, &frame) == 0u);
  CHECK(DataPacket_PackStatus(buf, NULL) == 0u);

  return 0;
}

static int test_classification(void)
{
  data_motion_row_t rows[DATA_PACKET_MOTION_MAX_ROWS];
  data_packet_motion_t motion;
  uint8_t frame[DATA_PACKET_SIZE_MOTION];

  CHECK(DataPacket_FrameSize(0u) == 0u);
  CHECK(DataPacket_FrameSize(5u) == 0u);
  CHECK(DataPacket_FrameSize(DATA_PACKET_TYPE_TEMP) == DATA_PACKET_SIZE_TEMP);
  CHECK(DataPacket_FrameSize(DATA_PACKET_TYPE_MOTION) ==
        DATA_PACKET_SIZE_MOTION);
  CHECK(DataPacket_FrameSize(DATA_PACKET_TYPE_ACTIVITY) ==
        DATA_PACKET_SIZE_ACTIVITY);
  CHECK(DataPacket_FrameSize(DATA_PACKET_TYPE_STATUS) ==
        DATA_PACKET_SIZE_STATUS);

  fill_rows(rows, DATA_PACKET_MOTION_MAX_ROWS);
  motion.counter = 0u;
  motion.timestamp = 0u;
  motion.tick = 0u;
  motion.rows = rows;
  motion.count = DATA_PACKET_MOTION_MAX_ROWS;

  CHECK(DataPacket_PackMotion(frame, &motion) == DATA_PACKET_SIZE_MOTION);

  /* Wrong marker. */
  frame[0] = 0x00;
  CHECK(DataPacket_Type(frame, DATA_PACKET_SIZE_MOTION) == 0u);
  frame[0] = DATA_PACKET_MARKER;

  /* Unknown type. */
  frame[1] = 0x09;
  CHECK(DataPacket_Type(frame, DATA_PACKET_SIZE_MOTION) == 0u);
  frame[1] = DATA_PACKET_TYPE_MOTION;

  /* Wrong length, both short and long. */
  CHECK(DataPacket_Type(frame, DATA_PACKET_SIZE_MOTION - 1u) == 0u);
  CHECK(DataPacket_Type(frame, DATA_PACKET_SIZE_MOTION + 1u) == 0u);

  /* A 16-byte frame cannot be a motion frame. */
  CHECK(DataPacket_Type(frame, DATA_PACKET_SIZE_STATUS) == 0u);

  CHECK(DataPacket_Type(NULL, DATA_PACKET_SIZE_MOTION) == 0u);
  CHECK(DataPacket_Type(frame, 0u) == 0u);
  CHECK(DataPacket_Type(frame, 1u) == 0u);
  CHECK(DataPacket_Type(frame, 2u) == 0u);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_temp_frame();
  failures += test_motion_frame();
  failures += test_activity_frame();
  failures += test_status_frame();
  failures += test_classification();

  if (failures != 0)
  {
    printf("FAILED: %d test(s)\n", failures);
    return 1;
  }

  printf("PASS: %u checks\n", g_checks);
  return 0;
}
