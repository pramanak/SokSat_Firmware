# Human Demo API — DATA-03 Part A

The live pipeline service that sits between the BLE bridge and the judge UI.

> **Contract status: draft.** The UI/WebSocket schema is owned by the UI
> teammate and has not been fixed yet. This document only covers the
> contract-independent endpoints shipped in Part A. There is **no WebSocket**
> yet.
>
> For the full acquisition → communication → storage → monitoring view, see
> [data-pipeline.md](data-pipeline.md).

## Flow

```
collar ──BLE──▶ bridge.py ──TCP 9000──▶ human-demo-api
                                           ├─ latest IMU / temperature / status
                                           ├─ InfluxDB + JSONL sessions
                                           ├─ POST /api/activity (external result)
                                           └─ POST /api/command (PRED/BEACON/TIME)
```

- Input: raw COM-01 frames on TCP `9000` (the bridge already reassembles BLE
  chunks; serial frames are passed through unchanged).
- Output: REST on `8000`, Swagger at `/docs`.
- Classification/activity is **not computed here**. Your teammate's UI or
  classifier posts results to `/api/activity`; the API stores and reports them.

## Endpoints

### `GET /api/health`

```json
{"status": "ok", "service": "human-demo-api"}
```

### `GET /api/status`

Provisional internal snapshot. Field names may change when the UI contract is
fixed.

```json
{
  "service": "human-demo-api",
  "contract": "draft; UI schema pending",
  "link": {
    "state": "connected",
    "peer": "('172.18.0.1', 51234)",
    "device_id": "3076f5f4187a",
    "dev_eui": "3076f5fffef4187a",
    "frames": 42,
    "bytes": 7521,
    "crc_errors": 0,
    "malformed": 0,
    "counts": {"imu": 36, "temperature": 3, "status": 3, "weight": 1},
    "seq": {"imu": 1296, "temperature": 45, "status": 10, "weight": 4},
    "gaps": {"imu": 0, "temperature": 0, "status": 0, "weight": 0},
    "last_frame_age_ms": 210,
    "rate_hz": 1.5
  },
  "devices": {
    "3076f5fffef4187a": {
      "device_id": "3076f5f4187a",
      "role": "collar",
      "label": "Collar 01",
      "counts": {"imu": 36, "temperature": 3, "status": 3},
      "latest": {}
    },
    "a0b1c2fffed3e4f5": {"device_id": "a0b1c2d3e4f5", "role": "scale", "counts": {"weight": 1}, "latest": {}}
  },
  "telemetry": {
    "imu": {"header": {"...": "..."}, "tick": 5000, "rows": ["...17 rows..."]},
    "temperature": {"ambient_c": 23.45, "object_c": 36.72, "ambient_valid": true},
    "status": {"led_state": 2, "beacon_active": true, "battery_mv": 4012},
    "weight": {"weight_g": 48750, "raw_counts": 1234567, "stable": true}
  },
  "weight_pairing": {"paired": true, "delta_s": 0.0, "window_s": 5.0},
  "activity": {
    "label": "walking",
    "confidence": 0.87,
    "probs": {"walking": 0.87},
    "metrics": {"windows": 3},
    "source": "ui",
    "device_id": "3076f5f4187a",
    "updated_at": 1795341600.1
  },
  "storage": {
    "influx": {"enabled": true, "points": 1028, "buffered": 0, "errors": 0},
    "session_file": "/data/sessions/20261123T124146-506-172.18.0.1_36760.jsonl"
  }
}
```

IMU rows expose both raw counts (`raw`) and scaled values (`ax_g`, `gx_dps`, …);
temperature is °C.

### `POST /api/activity`

Send the classification result from the teammate's pipeline/UI.

```bash
curl -X POST http://127.0.0.1:8000/api/activity \
  -H 'Content-Type: application/json' \
  -d '{"label":"walking","confidence":0.87,"probs":{"walking":0.87},"metrics":{"windows":3},"source":"ui"}'
```

- `label` required, 1–64 characters
- `confidence` 0–1
- `probs`/`metrics` optional objects
- `source` free text (default `external`)
- `device_id` optional; defaults to the last collar MAC seen

The result is:
- returned in `GET /api/status`
- written to InfluxDB as `human_demo_activity`
- appended to the current session JSONL as a `type: "activity"` record

### `POST /api/command`

Forward a command to the collar or weight station through the bridge.

```bash
curl -X POST http://127.0.0.1:8000/api/command \
  -H 'Content-Type: application/json' \
  -d '{"command":"BEACON:5"}'
```

Allowed prefixes: `PRED:`, `BEACON:`, `TIME:`, `TARE`, `CAL:`, `SCALE:`,
`COLLAR:`. `TARE`/`CAL:` go to the weight station; the other prefixes go to the
collar unless wrapped in `SCALE:`. Returns `409` when no bridge is connected.

## Not included yet

- WebSocket / live streaming (pending UI contract)
- activity classification, ML training or model management
- recordings, session list/download, calibration and ML endpoints

## Docker

- service `human-demo-api` (image `human-demo-api:0.1.0`)
- ports `127.0.0.1:8000` (REST) and `127.0.0.1:9000` (bridge)
- InfluxDB stays on `human-demo-influxdb`
- sessions in the `human-demo-sessions` volume
