# Human Demo Live Contract — v1.0

This is the contract the judge UI binds to. It is versioned (`contract: "1.0"`)
and additive changes are allowed within the same major version.

Base URL: `http://127.0.0.1:8000` (REST) and `ws://127.0.0.1:8000/ws/live`.
All timestamps are Unix seconds unless the field name ends in `_ms`.

## Bundled dashboard

`GET /` serves the reference dashboard from `demo/web/` (Khmer labels, NTC
temperature, activity classes, accelerometer/gyro sparklines and weight). It
uses the same `/api/live` snapshot for the first paint and `/ws/live` for
updates. `GET /docs` remains the OpenAPI page.

## REST snapshot — `GET /api/live`

A flat, UI-ready snapshot. It is safe to poll at 1 Hz; use the WebSocket for
smoother updates.

```json
{
  "v": 1,
  "service": "human-demo-api",
  "contract": "1.0",
  "server_time": 1795341600.1,
  "connected": true,
  "link": {
    "state": "connected",
    "peer": "('172.18.0.1', 51234)",
    "device_id": "3076f5f4187a",
    "dev_eui": "3076f5fffef4187a",
    "frames": 42,
    "crc_errors": 0,
    "malformed": 0,
    "last_frame_age_ms": 210,
    "stale": false,
    "rate_hz": 1.5,
    "bridge_connections": 1,
    "takeovers": 0
  },
  "freshness": {
    "last_frame_age_s": 0.21,
    "stale": false,
    "stale_after_s": 10.0,
    "streams": {"imu": 0.21, "temperature": 2.1, "weight": 0.5, "status": 0.9}
  },
  "activity": {
    "label": "walking",
    "confidence": 0.92,
    "classes": ["standing", "walking", "running"],
    "probs": {"standing": 0.03, "walking": 0.92, "running": 0.05},
    "metrics": {"windows": 3},
    "source": "classifier",
    "device_id": "3076f5f4187a",
    "updated_at": 1795341599.9
  },
  "temperature": {
    "c": 39.6,
    "sensor": "ntc",
    "valid": true,
    "updated_at": 1795341599.5
  },
  "motion": {
    "ax_ms2": 0.92,
    "ay_ms2": 0.24,
    "az_ms2": 5.79,
    "gx_dps": 9.2,
    "gy_dps": 0.6,
    "gz_dps": -0.3,
    "row_tick_ms": 200000,
    "rows": 17,
    "updated_at": 1795341600.0
  },
  "weight": {
    "weight_kg": 420.0,
    "weight_g": 420000,
    "stable": true,
    "calibrated": true,
    "paired": true,
    "updated_at": 1795341599.8
  },
  "battery": {"mv": 4012, "valid": true},
  "sensors": {"imu": true, "ntc": true},
  "weight_pairing": {"paired": true, "delta_s": 0.0, "window_s": 5.0},
  "devices": {},
  "history": {"count": 120, "last_id": 120},
  "ws": {"clients": 1, "dropped": 0}
}
```

- `temperature.sensor` is `ntc` for the demo collar. Legacy MLX captures
  decode as `mlx90632`.
- `motion` is the newest IMU row; the full 17-row batch is in `frame` events.
- `activity.probs` always contains every key in `classes` (missing classes are
  filled with `0.0`).
- `freshness.stale` becomes true after `stale_after_s` without a frame
  (`HUMAN_DEMO_STALE_AFTER_S`, default 10 s).

## WebSocket — `/ws/live`

### Query parameters

| Parameter | Default | Meaning |
|---|---|---|
| `kinds` | all | Comma list: `imu,temperature,status,weight` |
| `replay` | none | Send the last N buffered events after `hello` |
| `since` | none | Send events with `id > since` (reconnect gap fill) |
| `status_interval` | `0` | Seconds between periodic `status` events; `0` disables |

Examples:

```
ws://127.0.0.1:8000/ws/live?kinds=imu,temperature&replay=60
ws://127.0.0.1:8000/ws/live?since=1042
```

`activity` and `link` events are always delivered, even when `kinds` is set.

### Envelope

Every server event has:

```json
{"v": 1, "id": 42, "type": "frame", "ts": 1795341600.1}
```

`id` is monotonic for the lifetime of the API process. Use `since=<last id>`
after a reconnect to fill the gap without duplicates.

### `hello`

Sent immediately after the connection opens, before any replay events.

```json
{
  "v": 1,
  "type": "hello",
  "ts": 1795341600.1,
  "service": "human-demo-api",
  "contract": "1.0",
  "status": { "...": "same shape as GET /api/live" },
  "history": {"from": 40, "to": 99, "count": 60}
}
```

### `frame`

```json
{
  "v": 1,
  "id": 43,
  "type": "frame",
  "ts": 1795341600.2,
  "kind": "temperature",
  "device_id": "3076f5f4187a",
  "dev_eui": "3076f5fffef4187a",
  "received_at": 1795341600.2,
  "frame": {"header": {"...": "..."}, "temperature_c": 39.6, "sensor": "ntc"}
}
```

`kind` is `imu`, `temperature`, `status` or `weight`. `frame` is the decoded
payload from `payload.py`; IMU frames carry `rows` (17 rows, 40 ms apart) with
both `ax_g` and `ax_ms2`/`gx_dps`.

### `activity`

```json
{"v": 1, "id": 44, "type": "activity", "ts": 1795341600.3,
 "activity": {"label": "walking", "confidence": 0.92,
               "classes": ["standing", "walking", "running"],
               "probs": {"standing": 0.03, "walking": 0.92, "running": 0.05}}}
```

### `link`

Sent when the bridge connects or disconnects.

```json
{"v": 1, "id": 45, "type": "link", "ts": 1795341600.4,
 "state": "connected", "peer": "('172.18.0.1', 51234)",
 "device_id": "3076f5f4187a"}
```

### `status`

Only sent when `status_interval > 0`.

```json
{"v": 1, "id": 46, "type": "status", "ts": 1795341605.0,
 "status": { "...": "same shape as GET /api/live" }}
```

### `drop`

A slow client can lose old events. The server drops the oldest queued event
and sends:

```json
{"v": 1, "type": "drop", "ts": 1795341606.0, "dropped": 3}
```

### Client → server

| Message | Effect |
|---|---|
| `{"type": "ping"}` | Server replies `{"type": "pong", "ts": ...}` |
| `{"type": "subscribe", "kinds": ["imu"]}` | Change the frame filter; `null` means all |

## Activity POST — `POST /api/activity`

Unchanged from DATA-03 Part A, with the UI class order now fixed to
`standing, walking, running` (`HUMAN_DEMO_ACTIVITY_CLASSES` to override).

```bash
curl -X POST http://127.0.0.1:8000/api/activity \
  -H 'Content-Type: application/json' \
  -d '{"label":"walking","confidence":0.92,
       "probs":{"standing":0.03,"walking":0.92,"running":0.05},
       "source":"classifier"}'
```

## Commands — `POST /api/command`

`TARE` must be exact; the other prefixes require a non-empty argument:
`PRED:`, `BEACON:`, `TIME:`, `CAL:`, `SCALE:`, `COLLAR:`.
Returns `409` when no bridge is connected.

## Recordings

| Endpoint | Meaning |
|---|---|
| `GET /api/sessions` | List sessions with metadata (`records`, `kinds`, `devices`, `active`, …) |
| `GET /api/sessions/{name}` | One session's metadata |
| `GET /api/sessions/{name}/records?kind=&offset=&limit=` | JSONL records, newest file first |
| `GET /api/sessions/{name}/download` | NDJSON download |

`name` must be a plain `*.jsonl` filename; path traversal returns `400`.

## Compatibility

- `GET /api/status` remains the operations view. It keeps the old nested
  `telemetry` fields and adds `freshness`, `ws` and `history`.
- `address`/`status` field names are stable within `1.x`; new fields are
  additive.
