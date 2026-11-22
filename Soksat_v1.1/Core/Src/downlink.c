/*
 * downlink.c
 *
 * FPort 2 command parser and FPort 3 ACK builder.
 *
 * The module deliberately contains no HAL, modem or scheduling code. That
 * keeps the wire-format logic deterministic and testable on a host.
 */

#include "downlink.h"

#include <string.h>

static void put_u32_be(uint8_t *dst, uint32_t value)
{
  dst[0] = (uint8_t)(value >> 24);
  dst[1] = (uint8_t)(value >> 16);
  dst[2] = (uint8_t)(value >> 8);
  dst[3] = (uint8_t)value;
}

downlink_parse_status_t Downlink_Parse(const uint8_t *payload, uint8_t len,
                                       downlink_cmd_t *cmd)
{
  uint8_t arg_len;

  if ((payload == NULL) || (cmd == NULL))
  {
    return DOWNLINK_PARSE_BAD_LENGTH;
  }

  if (len < DOWNLINK_HEADER_SIZE)
  {
    return DOWNLINK_PARSE_BAD_LENGTH;
  }

  if (payload[0] != DOWNLINK_VERSION)
  {
    return DOWNLINK_PARSE_BAD_VERSION;
  }

  arg_len = payload[3];

  /* Reject both truncated and over-long frames: the declared argument
   * length must account for the entire received payload. */
  if ((uint16_t)DOWNLINK_HEADER_SIZE + (uint16_t)arg_len != (uint16_t)len)
  {
    return DOWNLINK_PARSE_BAD_LENGTH;
  }

  cmd->version = payload[0];
  cmd->opcode  = payload[1];
  cmd->seq     = payload[2];
  cmd->len     = arg_len;
  cmd->args    = &payload[DOWNLINK_HEADER_SIZE];

  return DOWNLINK_PARSE_OK;
}

uint8_t Downlink_BuildAck(uint8_t *out, uint8_t out_size, uint8_t opcode,
                          uint8_t seq, uint8_t result, const uint8_t *data,
                          uint8_t data_len)
{
  if (out == NULL)
  {
    return 0u;
  }

  if (out_size < DOWNLINK_ACK_HEADER_SIZE)
  {
    return 0u;
  }

  if (data_len > (uint8_t)(out_size - DOWNLINK_ACK_HEADER_SIZE))
  {
    return 0u;
  }

  if ((data_len > 0u) && (data == NULL))
  {
    return 0u;
  }

  out[0] = DOWNLINK_VERSION;
  out[1] = opcode;
  out[2] = seq;
  out[3] = result;

  if (data_len > 0u)
  {
    memcpy(&out[DOWNLINK_ACK_HEADER_SIZE], data, data_len);
  }

  return (uint8_t)(DOWNLINK_ACK_HEADER_SIZE + data_len);
}

uint8_t Downlink_PackConfig(uint8_t *out, uint8_t out_size,
                            const downlink_config_t *cfg)
{
  if ((out == NULL) || (cfg == NULL))
  {
    return 0u;
  }

  if (out_size < DOWNLINK_CONFIG_WIRE_SIZE)
  {
    return 0u;
  }

  out[0] = cfg->version;
  out[1] = cfg->power_state;
  out[2] = cfg->time_valid;
  out[3] = cfg->reserved;

  put_u32_be(&out[4], cfg->uplink_period_s);
  put_u32_be(&out[8], cfg->epoch_s);
  put_u32_be(&out[12], cfg->uptime_s);

  return DOWNLINK_CONFIG_WIRE_SIZE;
}
