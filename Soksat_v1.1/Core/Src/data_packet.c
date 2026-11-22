/*
 * data_packet.c
 *
 * Typed binary uplink frames. See data_packet.h for the wire formats.
 */

#include "data_packet.h"

#include <string.h>

static void put_be16(uint8_t *dst, uint16_t value)
{
  dst[0] = (uint8_t)((value >> 8) & 0xFFu);
  dst[1] = (uint8_t)(value & 0xFFu);
}

static void put_be32(uint8_t *dst, uint32_t value)
{
  dst[0] = (uint8_t)((value >> 24) & 0xFFu);
  dst[1] = (uint8_t)((value >> 16) & 0xFFu);
  dst[2] = (uint8_t)((value >> 8) & 0xFFu);
  dst[3] = (uint8_t)(value & 0xFFu);
}

/*
 * Convert degrees Celsius to 0.01 degC counts.
 *
 * Rounds half away from zero instead of truncating, and clamps to the
 * int16 range so a bad sensor read cannot wrap into a plausible value.
 */
static int16_t temp_to_counts(double celsius)
{
  double scaled = celsius * (double)DATA_PACKET_TEMP_SCALE;

  if (scaled >= 32767.0)
  {
    return (int16_t)32767;
  }
  if (scaled <= -32768.0)
  {
    return (int16_t)-32768;
  }

  return (int16_t)((scaled >= 0.0) ? (scaled + 0.5) : (scaled - 0.5));
}

uint8_t DataPacket_PackTemp(uint8_t *dst, const data_packet_temp_t *src)
{
  if ((dst == NULL) || (src == NULL))
  {
    return 0u;
  }

  dst[0] = DATA_PACKET_MARKER;
  dst[1] = DATA_PACKET_TYPE_TEMP;
  dst[2] = src->counter;
  dst[3] = src->flags;
  put_be32(&dst[4], src->timestamp);
  put_be16(&dst[8], (uint16_t)temp_to_counts(src->ambient_celsius));
  put_be16(&dst[10], (uint16_t)temp_to_counts(src->object_celsius));
  put_be16(&dst[12], src->battery_mv);

  return DATA_PACKET_SIZE_TEMP;
}

uint8_t DataPacket_PackMotion(uint8_t *dst, const data_packet_motion_t *src)
{
  uint8_t i;

  if ((dst == NULL) || (src == NULL) || (src->rows == NULL))
  {
    return 0u;
  }

  if ((src->count == 0u) || (src->count > DATA_PACKET_MOTION_MAX_ROWS))
  {
    return 0u;
  }

  dst[0] = DATA_PACKET_MARKER;
  dst[1] = DATA_PACKET_TYPE_MOTION;
  dst[2] = src->counter;
  put_be32(&dst[3], src->timestamp);
  put_be16(&dst[7], src->tick);

  for (i = 0u; i < src->count; i++)
  {
    uint8_t *row = &dst[DATA_PACKET_MOTION_HEADER_SIZE +
                        ((uint16_t)i * DATA_PACKET_MOTION_ROW_SIZE)];

    put_be16(&row[0],  (uint16_t)src->rows[i].ax);
    put_be16(&row[2],  (uint16_t)src->rows[i].ay);
    put_be16(&row[4],  (uint16_t)src->rows[i].az);
    put_be16(&row[6],  (uint16_t)src->rows[i].gx);
    put_be16(&row[8],  (uint16_t)src->rows[i].gy);
    put_be16(&row[10], (uint16_t)src->rows[i].gz);
  }

  return (uint8_t)(DATA_PACKET_MOTION_HEADER_SIZE +
                   ((uint16_t)src->count * DATA_PACKET_MOTION_ROW_SIZE));
}

uint16_t DataPacket_RowTick(uint16_t tick, uint8_t count, uint8_t index)
{
  uint16_t back;

  if ((count == 0u) || (index >= count))
  {
    return tick;
  }

  back = (uint16_t)(count - 1u - index);
  return (uint16_t)((tick - back) & 0xFFFFu);
}

uint8_t DataPacket_PackActivity(uint8_t *dst,
                                const data_packet_activity_t *src)
{
  if ((dst == NULL) || (src == NULL))
  {
    return 0u;
  }

  dst[0] = DATA_PACKET_MARKER;
  dst[1] = DATA_PACKET_TYPE_ACTIVITY;
  dst[2] = src->counter;
  dst[3] = src->flags;
  put_be32(&dst[4], src->timestamp);
  dst[8] = (src->head_down_pct > 100u) ? 100u : src->head_down_pct;
  dst[9] = src->activity_index;
  put_be16(&dst[10], src->steps);
  dst[12] = src->bouts;
  dst[13] = src->vibration;

  return DATA_PACKET_SIZE_ACTIVITY;
}

uint8_t DataPacket_PackStatus(uint8_t *dst,
                              const data_packet_status_t *src)
{
  uint8_t state_backlog;

  if ((dst == NULL) || (src == NULL))
  {
    return 0u;
  }

  state_backlog = (uint8_t)((src->power_state & DATA_PACKET_STATUS_STATE_MASK)
                            | (uint8_t)((src->backlog
                                         & DATA_PACKET_STATUS_BACKLOG_MAX)
                                        << DATA_PACKET_STATUS_BACKLOG_SHIFT));

  dst[0] = DATA_PACKET_MARKER;
  dst[1] = DATA_PACKET_TYPE_STATUS;
  dst[2] = src->counter;
  dst[3] = src->flags;
  put_be32(&dst[4], src->timestamp);
  put_be16(&dst[8], src->uptime_min);
  dst[10] = (uint8_t)src->rssi_dbm;
  dst[11] = (uint8_t)src->snr_quarter_db;
  put_be16(&dst[12], src->dropped);
  dst[14] = src->retries;
  dst[15] = state_backlog;

  return DATA_PACKET_SIZE_STATUS;
}

uint8_t DataPacket_FrameSize(uint8_t type)
{
  switch (type)
  {
    case DATA_PACKET_TYPE_TEMP:
      return DATA_PACKET_SIZE_TEMP;
    case DATA_PACKET_TYPE_MOTION:
      return DATA_PACKET_SIZE_MOTION;
    case DATA_PACKET_TYPE_ACTIVITY:
      return DATA_PACKET_SIZE_ACTIVITY;
    case DATA_PACKET_TYPE_STATUS:
      return DATA_PACKET_SIZE_STATUS;
    default:
      return 0u;
  }
}

uint8_t DataPacket_Type(const uint8_t *frame, uint8_t len)
{
  uint8_t type;
  uint8_t size;

  if ((frame == NULL) || (len < 3u))
  {
    return 0u;
  }

  if (frame[0] != DATA_PACKET_MARKER)
  {
    return 0u;
  }

  type = frame[1];

  /* The motion frame is the only variable-length type: a short batch is
   * valid when a mid-batch IMU read failed. Any K in 1..17 is accepted. */
  if (type == DATA_PACKET_TYPE_MOTION)
  {
    uint8_t body;

    if (len <= DATA_PACKET_MOTION_HEADER_SIZE)
    {
      return 0u;
    }

    body = (uint8_t)(len - DATA_PACKET_MOTION_HEADER_SIZE);
    if ((body % DATA_PACKET_MOTION_ROW_SIZE) != 0u)
    {
      return 0u;
    }
    if ((body / DATA_PACKET_MOTION_ROW_SIZE) > DATA_PACKET_MOTION_MAX_ROWS)
    {
      return 0u;
    }

    return type;
  }

  size = DataPacket_FrameSize(type);

  if ((size == 0u) || (len != size))
  {
    return 0u;
  }

  return type;
}
