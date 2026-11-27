# Human Demo Telemetry Payload

**Version 1** · applies to the ESP32 Human Demo collar and weight station and
every transport (BLE, USB serial, TCP bridge).

All multi-byte integers are **big-endian**. A frame is a 25-byte common header,
a type-specific body, and a 2-byte CRC.

| Type | Name | Frame size | Cadence |
|---|---|---|---|
| `0x01` | IMU | 234 B (full batch) | every 17 samples, i.e. 680 ms at 25 Hz |
| `0x02` | Temperature | 32 B | 1 Hz |
| `0x03` | Status / LED beacon | 37 B | on change + 1 Hz heartbeat |
| `0x04` | Weight | 36 B | stable change + 1 Hz heartbeat |

`device_id` is the 6-byte eFuse WiFi-STA MAC (`esp_read_mac(..., ESP_MAC_WIFI_STA)`),
not the BLE random address. The server derives a stable **DevEUI** from it as
`mac[0:3] FF FE mac[3:6]` (for example `30:76:f5:f4:18:7a` →
`3076f5fffef4187a`) and reports it next to the MAC. The DevEUI is derived, not
carried on the wire, so the frame layout and CRC are unchanged.

## Common header (25 bytes)

| Off | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 1 | `magic` | u8 | `0xA5` |
| 1 | 1 | `version` | u8 | `0x01` |
| 2 | 1 | `type` | u8 | `0x01` IMU, `0x02` temperature, `0x03` status |
| 3 | 1 | `flags` | u8 | see flags below |
| 4 | 6 | `device_id` | 6×u8 | WiFi-STA MAC |
| 10 | 2 | `sequence_number` | u16 | per type, wraps at 65536 |
| 12 | 8 | `timestamp` | u64 | Unix epoch ms at send time; `0` until time-synced |
| 20 | 4 | `uptime_ms` | u32 | milliseconds since boot |
| 24 | 1 | `body_len` | u8 | body size in bytes |
| 25 | n | `body` | — | type-specific, see below |
| 25+n | 2 | `crc16` | u16 | CRC-16/CCITT-FALSE over bytes `0 .. 24+n` |

**Flags**

| Bit | Name | Meaning |
|---|---|---|
| 0 | `TIME_VALID` | `timestamp` is a real Unix time |
| 1 | `DATA_VALID` | at least one valid reading in this frame |
| 2 | `PARTIAL_BATCH` | IMU only: fewer than 17 rows |
| 3–7 | reserved | must be `0` |

**Sequence number** is per type. A lost IMU batch shows up as a gap in the IMU
counter and does not disturb the temperature or status counters.

**Timestamp** is the send time of the frame, not the sensor conversion time.
Before the first `TIME:<unix_ms>` sync it is `0` and `TIME_VALID` is clear.
`uptime_ms` is always valid.

## `type = 0x01` — IMU (body 207 B, frame 234 B)

Send 17 samples per frame, oldest first, at 25 Hz.

| Body off | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 2 | `tick` | u16 | tick of the newest row, 40 ms per tick |
| 2 | 1 | `row_count` | u8 | 1–17 |
| 3 | 2 | `ax` | i16 | accel X, ±2 g (16384 counts/g) |
| 5 | 2 | `ay` | i16 | accel Y |
| 7 | 2 | `az` | i16 | accel Z |
| 9 | 2 | `gx` | i16 | gyro X, ±250 dps (131 counts/dps) |
| 11 | 2 | `gy` | i16 | gyro Y |
| 13 | 2 | `gz` | i16 | gyro Z |
| 15 | 12 | next row | — | same six `i16` values, repeated |

- Older rows are implied: `row[i].tick = (tick - (row_count - 1 - i)) mod 65536`.
- Emit when 17 rows are buffered (680 ms). If fewer than 17 rows are held and
  1 s passes with no new sample, emit a partial batch with `PARTIAL_BATCH` set.
- `tick` is the sample time of the newest row; `timestamp` is the send time.

## `type = 0x02` — Temperature (body 5 B, frame 32 B)

The demo collar uses a **10k NTC** (R25 = 10k, Beta 3950) on the ambient
channel. `object_c` is kept for wire compatibility and is marked invalid by
the NTC firmware. Older MLX90632 captures still decode; the server normalizes
both variants to `temperature_c` and `sensor`.

| Body off | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 2 | `ambient_c` | i16 | NTC temperature, 0.01 °C |
| 2 | 2 | `object_c` | i16 | object temperature, 0.01 °C (legacy) |
| 4 | 1 | `sensor_status` | u8 | see below |

| Bit | Name | Meaning |
|---|---|---|
| 0 | `AMBIENT_VALID` | `ambient_c` is valid (NTC) |
| 1 | `OBJECT_VALID` | `object_c` is valid (MLX legacy) |
| 2 | `OVERFLOW` | sensor range overflow |
| 3–7 | reserved | must be `0` |

- Emit once per second from the NTC task (16 ADC samples, trim 3, average 10).
- An invalid reading is `0`; the matching `sensor_status` bit is clear.
- Decoder normalization: `temperature_c` is `object_c` when `OBJECT_VALID` is
  set (legacy MLX), otherwise `ambient_c` when `AMBIENT_VALID` is set (NTC);
  `sensor` is `mlx90632`, `ntc` or `none`.

## `type = 0x04` — Weight (body 9 B, frame 36 B)

Weight-station node; firmware lives in the `Weight_Frimware_Human_Demo`
repository.

| Body off | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 4 | `weight_g` | i32 | calibrated weight in grams |
| 4 | 4 | `raw_counts` | i32 | raw HX711 value |
| 8 | 1 | `status` | u8 | see below |

| Bit | Name | Meaning |
|---|---|---|
| 0 | `STABLE` | reading has settled |
| 1 | `CALIBRATED` | a calibration factor is stored |
| 2 | `OVERLOAD` | load cell / ADC saturation |

- The station advertises as `ESP32-SCALE` and uses the same NUS service and
  frame format. Its MAC identifies it; the server pairs each weight frame with
  the nearest collar frame inside the configured window.
- Emit when the stable flag changes, plus a 1 Hz heartbeat.
- `DATA_VALID` is set when the reading is stable or calibrated.

## `type = 0x03` — Status / LED beacon (body 10 B, frame 37 B)

| Body off | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 1 | `led_state` | u8 | 0 off, 1 heartbeat, 2 beacon, 3 error |
| 1 | 1 | `beacon_flags` | u8 | bit0 active, bit1 campaign running, bit2 battery valid |
| 2 | 1 | `flashes_total` | u8 | requested flashes per burst |
| 3 | 1 | `flashes_remaining` | u8 | flashes left in the current burst |
| 4 | 1 | `last_command` | u8 | 0 none, 1 `LED_BEACON`, 2 `PRED`, 3 `TIME_SYNC` |
| 5 | 1 | `last_result` | u8 | 0 ok, 1 rejected, 2 timeout, 3 unsupported |
| 6 | 2 | `battery_mv` | u16 | millivolts; `0` when unknown |
| 8 | 1 | `error_code` | u8 | 0 = none |
| 9 | 1 | `reserved` | u8 | `0x00` |

- Emit immediately on any LED or beacon state change, plus a 1 Hz heartbeat.
- `BEACON:<n>` runs an STM32-style campaign: `n` flashes (100 ms on / 150 ms
  off) repeated for 60 s; `beacon_flags.bit1` is set while the campaign runs.

## CRC

**CRC-16/CCITT-FALSE**: polynomial `0x1021`, initial value `0xFFFF`, no input
or output reflection, xorout `0x0000`. The check value for the ASCII string
`"123456789"` is `0x29B1`.

The CRC covers the 25-byte header and the body; it is appended as a big-endian
`u16` immediately after the body.

## Transport

- **USB serial and TCP bridge:** frames back to back. The receiver scans for
  `0xA5`, waits for `25 + body_len + 2` bytes, and validates the CRC. On a bad
  magic, version, type or CRC it advances one byte and rescans.
- **BLE:** one notification per frame when the negotiated MTU is at least 237
  (the firmware requests 247). Below that, an IMU frame is split with a 1-byte
  envelope: `0x01` starts a frame, `0x02` continues it, each chunk carries at
  most `MTU - 4` payload bytes. The receiver concatenates chunks until it has
  the full frame, then decodes.
- **Commands** (ASCII, newline-terminated, over the BLE RX characteristic or
  USB serial): `PRED:<label>`, `BEACON:<n>`, `TIME:<unix_ms>` for the collar;
  `TARE`, `CAL:<grams>` for the weight station. `TIME` stores a `millis()`
  offset; `timestamp` stays `0` until the first sync.

## Activity

The collar sends raw telemetry only; there is no activity field on the wire.
The pipeline classifies sliding 2 s windows and adds the result to the stored
record:

| Value | Label |
|---|---|
| 0 | unknown |
| 1 | still |
| 2 | walking |
| 3 | running |
| 4 | sitting |
| 5 | standing |
| 6 | uncertain |

The record carries `activity.label`, `activity.confidence` (0–1) and
`activity.source = "pipeline"`.

## Versioning

Any change to a field, its size, its offset, or its meaning bumps `version`.
A receiver rejects unknown versions and non-zero reserved bytes. Fields are
never reordered or removed within a version.
