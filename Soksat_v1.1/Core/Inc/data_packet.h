/*
 * data_packet.h
 *
 * Typed binary uplink frames for the Soksat collar.
 *
 * Three control frames are at most 16 bytes; the motion frame is larger
 * because it carries a batch of 17 samples:
 *
 *   0       1     marker     0xA5
 *   1       1     type       1 temp, 2 motion, 3 activity, 4 status
 *   2       1     counter    per-type application counter
 *   3       1     flags      temp, activity and status only
 *   4       4     timestamp  uint32 BE, Unix seconds, 0 = not synced
 *
 * The motion frame has no flags byte: bytes 3..6 are the timestamp and
 * the 16-bit tick follows at 7.
 *
 * All multi-byte fields are big-endian. Identity comes from the LoRaWAN
 * DevEUI; the payload carries no device ID.
 */

#ifndef DATA_PACKET_H
#define DATA_PACKET_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Marker byte placed at offset 0 of every frame. */
#define DATA_PACKET_MARKER            0xA5u

/** Frame types. */
#define DATA_PACKET_TYPE_TEMP         0x01u
#define DATA_PACKET_TYPE_MOTION       0x02u
#define DATA_PACKET_TYPE_ACTIVITY     0x03u
#define DATA_PACKET_TYPE_STATUS       0x04u

/** On-wire sizes, in bytes. */
#define DATA_PACKET_SIZE_TEMP         14u
#define DATA_PACKET_SIZE_ACTIVITY     14u
#define DATA_PACKET_SIZE_STATUS       16u

/*
 * Batched motion frame (type 2).
 *
 *   offset  size  field
 *   ------  ----  -----------------------------------------------
 *   0       1     marker     0xA5
 *   1       1     type       2
 *   2       1     counter    per-type application counter
 *   3       4     timestamp  uint32 BE, Unix seconds
 *   7       2     tick       uint16 BE, 40 ms per tick (25 Hz)
 *   9       12K   rows, oldest first
 *
 * Each row is six big-endian int16 values: ax ay az gx gy gz.
 * Accelerometer full scale is +/-2 g (16384 counts/g) and the gyroscope
 * +/-250 dps (131 counts/dps).
 *
 * Only the newest row tick is transmitted. Older rows are implied:
 *
 *   row[i].tick = (tick - (K - 1 - i)) mod 65536
 *
 * A full batch of 17 rows spans 680 ms and is 9 + 12*17 = 213 bytes.
 * 213 bytes at SF7 is ~359 ms on air, still inside the AS923 400 ms
 * dwell limit.
 */

/** Fixed part of the motion frame before the rows. */
#define DATA_PACKET_MOTION_HEADER_SIZE 9u

/** Size of one motion row: ax, ay, az, gx, gy, gz (int16 each). */
#define DATA_PACKET_MOTION_ROW_SIZE    12u

/** Samples per batch. */
#define DATA_PACKET_MOTION_MAX_ROWS    17u

/** On-wire size of a full motion frame. */
#define DATA_PACKET_SIZE_MOTION        \
  (DATA_PACKET_MOTION_HEADER_SIZE +    \
   (DATA_PACKET_MOTION_ROW_SIZE * DATA_PACKET_MOTION_MAX_ROWS))

/** Duration of one tick, in milliseconds (25 Hz). */
#define DATA_PACKET_MOTION_TICK_MS     40u

/** Tick modulus; the field is 16 bits wide. */
#define DATA_PACKET_MOTION_TICK_WRAP   65536u

/** Accelerometer counts per g at +/-2 g full scale. */
#define DATA_PACKET_ACCEL_COUNTS_PER_G 16384

/** Gyroscope counts per degree/second at +/-250 dps. */
#define DATA_PACKET_GYRO_COUNTS_PER_DPS 131

/** Temperature scale: 1 count = 0.01 degree Celsius. */
#define DATA_PACKET_TEMP_SCALE         100

/** Flags carried by the temp, activity and status frames. */
#define DATA_PACKET_FLAG_TIME_VALID   0x01u
#define DATA_PACKET_FLAG_IMU_OK       0x02u
#define DATA_PACKET_FLAG_TEMP_OK      0x04u
#define DATA_PACKET_FLAG_BACKLOG      0x08u

/** Activity vibration field: 1 count = 8 mg peak-to-peak. */
#define DATA_PACKET_VIBRATION_MG_PER_LSB 8u

/** Status frame: SNR is encoded in 0.25 dB steps. */
#define DATA_PACKET_SNR_QUARTER_DB    4

/** Status frame: low two bits are the power state. */
#define DATA_PACKET_STATUS_STATE_MASK 0x03u
/** Status frame: upper six bits are the backlog depth. */
#define DATA_PACKET_STATUS_BACKLOG_SHIFT 2u
#define DATA_PACKET_STATUS_BACKLOG_MAX   63u

/** Temp frame: ambient and object temperature, battery. */
typedef struct
{
  uint8_t  counter;
  uint8_t  flags;      /**< DATA_PACKET_FLAG_* */
  uint32_t timestamp;  /**< Unix seconds, 0 when unknown */
  double   ambient_celsius;
  double   object_celsius;
  uint16_t battery_mv;
} data_packet_temp_t;

/** One IMU sample inside a motion batch. */
typedef struct
{
  int16_t ax; /**< accelerometer X, raw counts */
  int16_t ay; /**< accelerometer Y, raw counts */
  int16_t az; /**< accelerometer Z, raw counts */
  int16_t gx; /**< gyroscope X, raw counts     */
  int16_t gy; /**< gyroscope Y, raw counts     */
  int16_t gz; /**< gyroscope Z, raw counts     */
} data_motion_row_t;

/** A batch of consecutive IMU samples. */
typedef struct
{
  uint8_t  counter;
  uint32_t timestamp;
  uint16_t tick;                  /**< tick of the newest row */
  const data_motion_row_t *rows;  /**< samples, oldest first  */
  uint8_t  count;                 /**< 1..DATA_PACKET_MOTION_MAX_ROWS */
} data_packet_motion_t;

/** Activity frame: summary of the samples since the previous frame. */
typedef struct
{
  uint8_t  counter;
  uint8_t  flags;
  uint32_t timestamp;
  uint8_t  head_down_pct;   /**< 0..100 */
  uint8_t  activity_index;  /**< mean |a| deviation, mg, capped 255 */
  uint16_t steps;           /**< movement events */
  uint8_t  bouts;           /**< head-up -> head-down transitions */
  uint8_t  vibration;       /**< peak-to-peak |a|, 8 mg per count */
} data_packet_activity_t;

/** Status frame: link health and backlog depth. */
typedef struct
{
  uint8_t  counter;
  uint8_t  flags;
  uint32_t timestamp;
  uint16_t uptime_min;
  int8_t   rssi_dbm;
  int8_t   snr_quarter_db;  /**< SNR in 0.25 dB steps */
  uint16_t dropped;
  uint8_t  retries;
  uint8_t  power_state;     /**< 0..3 */
  uint8_t  backlog;         /**< 0..63 records */
} data_packet_status_t;

/**
 * @brief Serialise the temperature frame.
 *
 * @return DATA_PACKET_SIZE_TEMP, or 0 on a null pointer.
 */
uint8_t DataPacket_PackTemp(uint8_t *dst, const data_packet_temp_t *src);

/**
 * @brief Serialise a batched motion frame.
 *
 * @return 9 + 12 * count, or 0 when the batch is malformed.
 */
uint8_t DataPacket_PackMotion(uint8_t *dst, const data_packet_motion_t *src);

/**
 * @brief Serialise the activity frame.
 *
 * @return DATA_PACKET_SIZE_ACTIVITY, or 0 on a null pointer.
 */
uint8_t DataPacket_PackActivity(uint8_t *dst,
                                const data_packet_activity_t *src);

/**
 * @brief Serialise the status frame.
 *
 * @return DATA_PACKET_SIZE_STATUS, or 0 on a null pointer.
 */
uint8_t DataPacket_PackStatus(uint8_t *dst,
                              const data_packet_status_t *src);

/**
 * @brief Reconstruct the tick of one row in a batch.
 *
 * @param[in] tick   tick of the newest row
 * @param[in] count  number of rows in the batch
 * @param[in] index  row index, 0 = oldest
 *
 * @return the row's tick
 */
uint16_t DataPacket_RowTick(uint16_t tick, uint8_t count, uint8_t index);

/**
 * @brief Classify a frame.
 *
 * @return the type byte (1..4), or 0 when the marker, type or length is
 *         not a valid collar frame.
 */
uint8_t DataPacket_Type(const uint8_t *frame, uint8_t len);

/** @return the on-wire size for @p type, or 0 when the type is unknown. */
uint8_t DataPacket_FrameSize(uint8_t type);

#ifdef __cplusplus
}
#endif

#endif /* DATA_PACKET_H */
