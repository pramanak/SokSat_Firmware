# Collar uplink payloads

Four typed frames share fPort 2. Three control frames are at most 16 bytes;
the motion frame carries a batch of 17 samples. Every frame starts with
`0xA5`, carries a **type byte** and a **Unix timestamp**, so the backend never
has to infer the layout from length or the time from arrival order.

All multi-byte fields are big-endian. Identity comes from the LoRaWAN DevEUI.

## Common header

| Off | Sz | Field | Notes |
|---|---|---|---|
| +0 | 1 | marker | `0xA5` |
| +1 | 1 | type | 1 temp, 2 motion, 3 activity, 4 status |
| +2 | 1 | counter | per-type application counter, wraps at 255 |
| +3 | 1 | flags | temp / activity / status only, see below |
| +4 | 4 | timestamp | uint32 BE, Unix seconds, `0` = clock not synced |

The motion frame omits the flags byte: `+3` is the first timestamp byte and
the 16-bit tick follows at `+7`.

### Flags

| Bit | Meaning |
|---|---|
| 0 | `time_valid` — timestamp is real |
| 1 | `imu_ok` — last IMU read succeeded |
| 2 | `temp_ok` — last temperature read succeeded |
| 3 | `backlog` — this frame is late, sent from the buffer |
| 4–7 | reserved, 0 |

## 1 — Temperature, 14 bytes

| Off | Sz | Type | Field | Scale | Range |
|---|---|---|---|---|---|
| +8 | 2 | i16 BE | ambient | ×100 | ±327.67 °C |
| +10 | 2 | i16 BE | object | ×100 | ±327.67 °C |
| +12 | 2 | u16 BE | battery | 1 mV | 0–65 535 mV |

Encoding rounds half away from zero and clamps to int16, so a failed sensor
read cannot wrap into a plausible temperature.

## 2 — Motion, `9 + 12K` bytes (K = 1..17)

| Off | Sz | Type | Field |
|---|---|---|---|
| +3 | 4 | u32 BE | timestamp |
| +7 | 2 | u16 BE | tick, 40 ms per count (25 Hz) |
| +9 | 12K | rows | oldest first |

Each row is six big-endian int16 values: `ax ay az gx gy gz`. Accelerometer
full scale is ±2 g (16384 counts/g), gyroscope ±250 dps (131 counts/dps).

Only the newest row tick is on the wire; earlier rows count down:

```
row[i].tick = (tick - (K - 1 - i)) mod 65536
```

A full batch of 17 rows spans 680 ms and is **213 bytes**. 213 bytes at SF7
is ~359 ms on air, still inside the AS923 400 ms dwell limit. A short batch
is valid: if an IMU read fails mid-batch the frame is sent with the rows
collected so far, and the length itself tells the decoder how many.

### Decoder output (ML contract)

The integers on the wire are exact counts; the decoder converts them and
always reports engineering units:

| JSON field | Unit | Type |
|---|---|---|
| `ax_g`, `ay_g`, `az_g` | g | float |
| `gx_dps`, `gy_dps`, `gz_dps` | deg/s | float |
| `tick` | 40 ms | int |

- Missing data is **`null`**, never `NaN`: a temperature frame with the
  `temp_ok` flag clear gives `temp_amb_c: null` / `temp_obj_c: null`, an
  activity frame with `imu_ok` clear gives all motion summaries as `null`.
- Raw counts are available with `--raw` (or `decode(payload, include_raw=True)`)
  under a per-row `raw` object; they are not part of the default contract.
- Output is serialised with `allow_nan=False`, so an invalid value cannot
  reach the consumer as JSON `NaN`.
- Gaps between motion frames are not filled: consumers see the `tick`/
  timestamp jump and must not upsample blindly.

### InfluxDB schema

`records()` / `line_protocol()` in `decode_payload.py` produce the storage
shape directly (CLI: `--influx --dev-eui <id>`).

**Measurement:** `lora_rx`

Tags (all strings):

| Tag | Value |
|---|---|
| `dev_eui` | 16-hex device id, used as the cow id |
| `type` | `motion` / `temperature` / `activity` / `status` |
| `gateway_id` | gateway identifier from the MQTT envelope |
| `data_rate` | LoRa data rate from the MQTT envelope |

Fields:

| `type` | Fields |
|---|---|
| motion | `ax_g`, `ay_g`, `az_g`, `gx_dps`, `gy_dps`, `gz_dps`, `tick`, `counter`, `payload_hex` — one point per row |
| temperature | `temp_amb_c`, `temp_obj_c`, `battery_mv`, `flags`, `counter` |
| activity | `head_down_pct`, `activity_index`, `steps`, `bouts`, `vibration_mg`, `flags`, `counter` |
| status | `uptime_min`, `rssi_dbm`, `snr_db`, `samples_dropped`, `tx_retries`, `state`, `backlog`, `flags`, `counter` |

The point timestamp comes from the frame, not a tag: `timestamp` for the
control frames, and `timestamp + (row.tick - tick) * 40 ms` for each motion
row. Fields that are `null` are omitted from the line protocol (Influx has no
null); nothing is written as `NaN`.

## 3 — Activity, 14 bytes

| Off | Sz | Type | Field | Scale |
|---|---|---|---|---|
| +8 | 1 | u8 | head-down share | 1 % |
| +9 | 1 | u8 | activity index | 1 mg mean deviation from 1 g |
| +10 | 2 | u16 BE | steps | movement events |
| +12 | 1 | u8 | bouts | head-up → head-down transitions |
| +13 | 1 | u8 | vibration | 8 mg peak-to-peak |

The summary covers the motion rows since the previous activity frame. It is
computed on device so the radio only carries the result, not the samples.

## 4 — Status, 16 bytes

| Off | Sz | Type | Field | Scale |
|---|---|---|---|---|
| +8 | 2 | u16 BE | uptime | 1 min |
| +10 | 1 | i8 | RSSI | 1 dBm |
| +11 | 1 | i8 | SNR | 0.25 dB |
| +12 | 2 | u16 BE | dropped | frames/samples lost |
| +14 | 1 | u8 | TX retries | 1 |
| +15 | 1 | u8 | state + backlog | bits 0–1 state, bits 2–7 depth (0–63) |

RSSI and SNR come from the most recent downlink.

## Sizes and airtime

| Type | Frame | App bytes | PHY bytes | Airtime SF7 |
|---|---|---|---|---|
| 1 temp | fixed | 14 | 27 | 66.8 ms |
| 2 motion | 9 + 12K | 21–213 | 34–226 | 73–359 ms |
| 3 activity | fixed | 14 | 27 | 66.8 ms |
| 4 status | fixed | 16 | 29 | 66.8 ms |

## Detection and validation

A frame is valid when **all** hold:

1. `payload[0] == 0xA5`
2. `payload[1]` is 1–4
3. temp/activity/status: `len` equals that type's fixed size
4. motion: `len == 9 + 12K` with K in 1..17

Length alone is not sufficient: temp and activity are both 14 bytes and
status is 16. The type byte is mandatory.

## Decoded JSON

`tools/decode_payload.py` returns `layout: "temperature" | "motion" |
"activity" | "status"` with the fields above already scaled:

```json
{"layout": "temperature", "counter": 5, "timestamp": 1794916800, "flags": 5,
 "temp_amb_c": 25.34, "temp_obj_c": -12.34, "battery_mv": 3892}
```

For InfluxDB, `--influx --dev-eui <id> [--gateway-id <id>] [--data-rate <dr>]`
prints measurement `lora_rx` line protocol with the tags and fields listed in
the schema above.

## Version history

| Version | Format | Status |
|---|---|---|
| v1 | 14-byte telemetry, layout by length | superseded |
| v2 | `4 + 12K` batched motion, layout by length | superseded |
| **v3** | **typed frames; motion batch + 3 small frames** | **current** |

The v1/v2 decoders are gone; firmware built before this change will not be
understood by the current decoder, and vice versa.
