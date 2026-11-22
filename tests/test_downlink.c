/*
 * test_downlink.c
 *
 * Host test for the FPort 2 command parser and FPort 3 ACK builder.
 *
 * Build and run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -I Soksat_v1.1/Core/Inc \
 *       Soksat_v1.1/Core/Src/downlink.c tests/test_downlink.c \
 *       -o /tmp/test_downlink
 *   /tmp/test_downlink
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "downlink.h"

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

static int test_valid_frames(void)
{
  downlink_cmd_t cmd;
  uint8_t force_sync[]   = { 0x01, 0x01, 0x2A, 0x00 };
  uint8_t force_uplink[] = { 0x01, 0x02, 0x07, 0x02, 0xAA, 0xBB };
  uint8_t get_config[]   = { 0x01, 0x03, 0x00, 0x00 };

  memset(&cmd, 0, sizeof(cmd));
  CHECK(Downlink_Parse(force_sync, sizeof(force_sync), &cmd) ==
        DOWNLINK_PARSE_OK);
  CHECK(cmd.version == DOWNLINK_VERSION);
  CHECK(cmd.opcode == DOWNLINK_OP_FORCE_SYNC);
  CHECK(cmd.seq == 0x2A);
  CHECK(cmd.len == 0);
  CHECK(cmd.args == &force_sync[DOWNLINK_HEADER_SIZE]);

  memset(&cmd, 0, sizeof(cmd));
  CHECK(Downlink_Parse(force_uplink, sizeof(force_uplink), &cmd) ==
        DOWNLINK_PARSE_OK);
  CHECK(cmd.opcode == DOWNLINK_OP_FORCE_UPLINK);
  CHECK(cmd.seq == 0x07);
  CHECK(cmd.len == 2);
  CHECK(cmd.args[0] == 0xAA);
  CHECK(cmd.args[1] == 0xBB);

  memset(&cmd, 0, sizeof(cmd));
  CHECK(Downlink_Parse(get_config, sizeof(get_config), &cmd) ==
        DOWNLINK_PARSE_OK);
  CHECK(cmd.opcode == DOWNLINK_OP_GET_CONFIG);

  return 0;
}

static int test_bad_version(void)
{
  downlink_cmd_t cmd;
  uint8_t frame[] = { 0x02, 0x01, 0x01, 0x00 };

  CHECK(Downlink_Parse(frame, sizeof(frame), &cmd) ==
        DOWNLINK_PARSE_BAD_VERSION);
  return 0;
}

static int test_bad_length(void)
{
  downlink_cmd_t cmd;
  uint8_t too_short[]        = { 0x01, 0x01, 0x00 };
  uint8_t declared_too_long[] = { 0x01, 0x02, 0x01, 0x02, 0xAA };
  uint8_t declared_too_short[] = { 0x01, 0x02, 0x01, 0x01, 0xAA, 0xBB };
  uint8_t trailing_junk[]    = { 0x01, 0x02, 0x01, 0x00, 0xFF };

  CHECK(Downlink_Parse(too_short, sizeof(too_short), &cmd) ==
        DOWNLINK_PARSE_BAD_LENGTH);
  CHECK(Downlink_Parse(declared_too_long, sizeof(declared_too_long), &cmd) ==
        DOWNLINK_PARSE_BAD_LENGTH);
  CHECK(Downlink_Parse(declared_too_short, sizeof(declared_too_short), &cmd) ==
        DOWNLINK_PARSE_BAD_LENGTH);
  CHECK(Downlink_Parse(trailing_junk, sizeof(trailing_junk), &cmd) ==
        DOWNLINK_PARSE_BAD_LENGTH);
  CHECK(Downlink_Parse(NULL, 4, &cmd) == DOWNLINK_PARSE_BAD_LENGTH);
  return 0;
}

static int test_ack_builder(void)
{
  uint8_t ack[DOWNLINK_ACK_MAX];
  uint8_t data[] = { 0xDE, 0xAD, 0xBE, 0xEF };
  uint8_t len;

  len = Downlink_BuildAck(ack, sizeof(ack), DOWNLINK_OP_FORCE_SYNC, 0x2A,
                          DOWNLINK_RESULT_OK, NULL, 0);
  CHECK(len == DOWNLINK_ACK_HEADER_SIZE);
  CHECK(ack[0] == DOWNLINK_VERSION);
  CHECK(ack[1] == DOWNLINK_OP_FORCE_SYNC);
  CHECK(ack[2] == 0x2A);
  CHECK(ack[3] == DOWNLINK_RESULT_OK);

  len = Downlink_BuildAck(ack, sizeof(ack), DOWNLINK_OP_GET_CONFIG, 0x07,
                          DOWNLINK_RESULT_OK, data, sizeof(data));
  CHECK(len == DOWNLINK_ACK_HEADER_SIZE + sizeof(data));
  CHECK(memcmp(&ack[DOWNLINK_ACK_HEADER_SIZE], data, sizeof(data)) == 0);

  /* Header alone does not fit. */
  CHECK(Downlink_BuildAck(ack, 3, 0, 0, 0, NULL, 0) == 0);
  /* Header fits, data does not. */
  CHECK(Downlink_BuildAck(ack, 4, 0, 0, 0, data, 1) == 0);
  /* Data pointer missing but length non-zero. */
  CHECK(Downlink_BuildAck(ack, sizeof(ack), 0, 0, 0, NULL, 1) == 0);

  return 0;
}

static int test_config_pack(void)
{
  downlink_config_t cfg;
  uint8_t buf[DOWNLINK_CONFIG_WIRE_SIZE];

  memset(&cfg, 0, sizeof(cfg));
  cfg.version         = DOWNLINK_CONFIG_VERSION;
  cfg.power_state     = 1;
  cfg.time_valid      = 1;
  cfg.uplink_period_s = 300;
  cfg.epoch_s         = 0x11223344UL;
  cfg.uptime_s        = 0x55667788UL;

  CHECK(Downlink_PackConfig(buf, sizeof(buf), &cfg) ==
        DOWNLINK_CONFIG_WIRE_SIZE);

  CHECK(buf[0] == DOWNLINK_CONFIG_VERSION);
  CHECK(buf[1] == 1);
  CHECK(buf[2] == 1);
  CHECK(buf[3] == 0);
  CHECK(buf[4] == 0x00);
  CHECK(buf[5] == 0x00);
  CHECK(buf[6] == 0x01);
  CHECK(buf[7] == 0x2C); /* 300 */
  CHECK(buf[8] == 0x11);
  CHECK(buf[9] == 0x22);
  CHECK(buf[10] == 0x33);
  CHECK(buf[11] == 0x44);
  CHECK(buf[12] == 0x55);
  CHECK(buf[13] == 0x66);
  CHECK(buf[14] == 0x77);
  CHECK(buf[15] == 0x88);

  CHECK(Downlink_PackConfig(buf, sizeof(buf) - 1, &cfg) == 0);
  CHECK(Downlink_PackConfig(NULL, sizeof(buf), &cfg) == 0);
  CHECK(Downlink_PackConfig(buf, sizeof(buf), NULL) == 0);

  return 0;
}

int main(void)
{
  int failures = 0;

  failures += test_valid_frames();
  failures += test_bad_version();
  failures += test_bad_length();
  failures += test_ack_builder();
  failures += test_config_pack();

  if (failures == 0)
  {
    printf("PASS: %u downlink checks\n", g_checks);
  }
  else
  {
    printf("FAILED: %d case(s)\n", failures);
  }

  return failures;
}
