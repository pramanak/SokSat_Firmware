/*
 * downlink.h
 *
 * FPort 2 downlink command parser and FPort 3 ACK builder.
 *
 * Downlink frame (FPort 2):
 *
 *   offset  size  field
 *   ------  ----  ------------------------------------------
 *   0       1     version (DOWNLINK_VERSION)
 *   1       1     opcode (downlink_opcode_t)
 *   2       1     sequence number, echoed in the ACK
 *   3       1     argument length N
 *   4       N     arguments
 *
 * ACK frame (uplink, FPort 3):
 *
 *   offset  size  field
 *   ------  ----  ------------------------------------------
 *   0       1     version (DOWNLINK_VERSION)
 *   1       1     opcode, echoed from the command
 *   2       1     sequence, echoed from the command
 *   3       1     result (downlink_result_t)
 *   4       M     optional response data
 *
 * This module is free of modem and hardware dependencies so the parser and
 * the ACK/config packing can be unit-tested on a host.
 */

#ifndef DOWNLINK_H
#define DOWNLINK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Application port used for telemetry and downlink commands. */
#define DOWNLINK_PORT                2u

/** Application port used for command acknowledgements. */
#define DOWNLINK_ACK_PORT            3u

/** Version of the command/ACK frame format. */
#define DOWNLINK_VERSION             0x01u

/** Size of the fixed command header: version, opcode, seq, length. */
#define DOWNLINK_HEADER_SIZE         4u

/** Size of the fixed ACK header: version, opcode, seq, result. */
#define DOWNLINK_ACK_HEADER_SIZE     4u

/** Largest ACK this firmware can queue (header + config snapshot). */
#define DOWNLINK_ACK_MAX             32u

/** Wire size of the GET_CONFIG response block. */
#define DOWNLINK_CONFIG_WIRE_SIZE    16u

/** Version of the GET_CONFIG response block. */
#define DOWNLINK_CONFIG_VERSION      1u

/** Opcodes understood by this firmware. */
typedef enum
{
  DOWNLINK_OP_FORCE_SYNC   = 0x01, /*!< request a LoRaWAN DeviceTimeReq   */
  DOWNLINK_OP_FORCE_UPLINK = 0x02, /*!< send a telemetry uplink now       */
  DOWNLINK_OP_GET_CONFIG   = 0x03, /*!< return the configuration snapshot */
  DOWNLINK_OP_LED          = 0x04, /*!< flash the status LED N times      */

  /* Reserved for the next firmware stages. */
  DOWNLINK_OP_SET_TIME     = 0x10,
  DOWNLINK_OP_SET_POWER    = 0x20,
  DOWNLINK_OP_SET_TX       = 0x21,
  DOWNLINK_OP_SET_CONFIG   = 0x30
} downlink_opcode_t;

/** Result codes returned in the ACK. */
typedef enum
{
  DOWNLINK_RESULT_OK            = 0x00, /*!< command executed                  */
  DOWNLINK_RESULT_UNKNOWN_OP    = 0x01, /*!< opcode not recognised             */
  DOWNLINK_RESULT_BAD_VERSION   = 0x02, /*!< frame version unsupported         */
  DOWNLINK_RESULT_BAD_LENGTH    = 0x03, /*!< length field does not match frame */
  DOWNLINK_RESULT_UNSUPPORTED   = 0x04, /*!< recognised but not implemented    */
  DOWNLINK_RESULT_INTERNAL      = 0x05, /*!< action failed locally             */
  DOWNLINK_RESULT_NOT_JOINED    = 0x06, /*!< device is not joined              */
  DOWNLINK_RESULT_INVALID_ARG   = 0x07  /*!< argument out of range             */
} downlink_result_t;

/** Parser outcome. */
typedef enum
{
  DOWNLINK_PARSE_OK = 0,
  DOWNLINK_PARSE_BAD_VERSION,
  DOWNLINK_PARSE_BAD_LENGTH
} downlink_parse_status_t;

/** A validated downlink command. */
typedef struct
{
  uint8_t        version; /*!< frame version                         */
  uint8_t        opcode;  /*!< downlink_opcode_t                     */
  uint8_t        seq;     /*!< sequence number, echoed in the ACK    */
  uint8_t        len;     /*!< argument length                       */
  const uint8_t *args;    /*!< points into the received frame buffer */
} downlink_cmd_t;

/** Logical configuration returned by GET_CONFIG. */
typedef struct
{
  uint8_t  version;         /*!< DOWNLINK_CONFIG_VERSION            */
  uint8_t  power_state;     /*!< 0 active, 1 low-power, 2 emergency */
  uint8_t  time_valid;      /*!< 1 when epoch_s is valid            */
  uint8_t  reserved;        /*!< must be 0                          */
  uint32_t uplink_period_s; /*!< nominal uplink period, seconds     */
  uint32_t epoch_s;         /*!< Unix time, 0 when not synchronised */
  uint32_t uptime_s;        /*!< seconds since boot                 */
} downlink_config_t;

/**
 * @brief Parse and validate an FPort 2 command frame.
 *
 * @param[in]  payload  received frame, may not be NULL
 * @param[in]  len      received frame length
 * @param[out] cmd      parsed command, may not be NULL
 *
 * @return DOWNLINK_PARSE_OK when the frame is well formed. On error the
 *         caller can still read the opcode/sequence bytes when the frame
 *         is long enough, so it can NACK with the original identifiers.
 */
downlink_parse_status_t Downlink_Parse(const uint8_t *payload, uint8_t len,
                                       downlink_cmd_t *cmd);

/**
 * @brief Build an ACK frame.
 *
 * @param[out] out       destination buffer
 * @param[in]  out_size  size of @p out
 * @param[in]  opcode    opcode echoed from the command
 * @param[in]  seq       sequence echoed from the command
 * @param[in]  result    downlink_result_t
 * @param[in]  data      optional response payload, may be NULL
 * @param[in]  data_len  length of @p data
 *
 * @return total ACK length, or 0 when the buffer is too small.
 */
uint8_t Downlink_BuildAck(uint8_t *out, uint8_t out_size, uint8_t opcode,
                          uint8_t seq, uint8_t result, const uint8_t *data,
                          uint8_t data_len);

/**
 * @brief Pack a configuration snapshot for GET_CONFIG.
 *
 * The fields are written big-endian, matching the telemetry payload.
 *
 * @param[out] out       destination buffer
 * @param[in]  out_size  size of @p out
 * @param[in]  cfg       configuration to pack
 *
 * @return DOWNLINK_CONFIG_WIRE_SIZE, or 0 when the buffer is too small.
 */
uint8_t Downlink_PackConfig(uint8_t *out, uint8_t out_size,
                            const downlink_config_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* DOWNLINK_H */
