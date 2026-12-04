# Human Demo API — DATA-03

The live pipeline service between the BLE bridge and the judge UI.

> **Contract: `1.0`.** The flat snapshot, WebSocket stream and recording
> endpoints are defined in [live-contract.md](live-contract.md). There is no
> authentication; the API is bound to localhost by the compose file.
>
> For the full acquisition → communication → storage → monitoring view, see
> [data-pipeline.md](data-pipeline.md).

## Flow

```
collar ──BLE──▶ bridge.py ──TCP 9000──▶ human-demo-api
                                           ├─ latest IMU / NTC / status / weight
                                           ├─ InfluxDB + JSONL sessions
                                           ├─ GET  /api/live
                                           ├─ WS   /ws/live
                                           ├─ POST /api/activity
                                           ├─ POST /api/command
                                           └─ GET  /api/sessions
```

- Input: raw COM-01 frames on TCP `9000` (the bridge already reassembles BLE
  chunks; serial frames are passed through unchanged).
- Output: REST on `8000`, WebSocket on `8000/ws/live`, Swagger at `/docs`.
- Classification/activity is **not computed here**. The UI or classifier posts
  results to `/api/activity`; the API stores, broadcasts and reports them.
  `tools/activity.py` is the bundled host-side producer (rule-based, ported
  from the legacy pipeline); see [activity.md](activity.md).

## Endpoints

| Method | Path | Purpose |
|---|---|---|
| GET | `/` | bundled live dashboard |
| GET | `/api/health` | container health |
| GET | `/api/status` | operations snapshot: link, freshness, devices, telemetry, storage |
| GET | `/api/live` | flat UI snapshot (activity, NTC, motion, weight, freshness) |
| WS | `/ws/live` | frame/activity/link stream with replay and filters |
| POST | `/api/activity` | external activity result |
| POST | `/api/command` | forward a command to the collar/weight station |
| GET | `/api/sessions` | list JSONL recordings |
| GET | `/api/sessions/{name}` | recording metadata |
| GET | `/api/sessions/{name}/records` | recording records |
| GET | `/api/sessions/{name}/download` | NDJSON download |

### `GET /`

The bundled dashboard from `demo/web/`: Khmer layout, NTC temperature,
activity bar, accelerometer/gyroscope sparklines, weight, connection pills and
the stale-data banner. It loads `/api/live` once and then follows `/ws/live`.

### `GET /api/live`

The shape is in [live-contract.md](live-contract.md). Key fields for the UI:

- `temperature.c` — NTC temperature; `temperature.sensor` is `ntc`
- `activity.label`, `activity.probs`, `activity.classes`
- `motion.ax_ms2/ay_ms2/az_ms2` and `gx_dps/gy_dps/gz_dps`
- `weight.weight_kg`
- `freshness.stale` and `freshness.last_frame_age_s`
- `sensors` and `battery` from the status frame

### `GET /api/status`

The operations view keeps the nested shape from Part A and adds:

- `link.stale`, `link.bridge_connections`, `link.takeovers`
- `freshness`, `ws`, `history`
- real `crc_errors` / `malformed` counters

### `WS /ws/live`

```bash
websocat 'ws://127.0.0.1:8000/ws/live?kinds=imu,temperature&replay=60'
```

Each connection receives a `hello`, optional replay, then live events. A
client can request a gap fill after reconnecting with `since=<last id>`.
`activity` and `link` events are always delivered.

### `POST /api/activity`

```bash
curl -X POST http://127.0.0.1:8000/api/activity \
  -H 'Content-Type: application/json' \
  -d '{"label":"walking","confidence":0.92,
       "probs":{"standing":0.03,"walking":0.92,"running":0.05},
       "source":"ui"}'
```

- `label` required, 1–64 characters
- `confidence` 0–1
- `probs`/`metrics` optional objects
- `source` free text (default `external`)
- `device_id` optional; defaults to the last collar MAC seen

The result is returned in `/api/status` and `/api/live`, written to
`human_demo_activity`, appended to the current JSONL session and broadcast on
the WebSocket.

### `POST /api/command`

```bash
curl -X POST http://127.0.0.1:8000/api/command \
  -H 'Content-Type: application/json' \
  -d '{"command":"BEACON:5"}'
```

`TARE` must be exact. The other prefixes require an argument: `PRED:`,
`BEACON:`, `TIME:`, `CAL:`, `SCALE:`, `COLLAR:`. `TARE`/`CAL:` go to the
weight station; the other prefixes go to the collar unless wrapped in `SCALE:`.
Returns `409` when no bridge is connected.

### `GET /api/sessions`

```bash
curl http://127.0.0.1:8000/api/sessions
curl 'http://127.0.0.1:8000/api/sessions/20261123T124146-506-127.0.0.1_36760.jsonl'
curl 'http://127.0.0.1:8000/api/sessions/20261123T124146-506-127.0.0.1_36760.jsonl/records?kind=temperature&limit=100'
```

The current bridge session is marked `active: true`. Download returns the raw
NDJSON (`application/x-ndjson`).

## Configuration

| Variable | Default | Meaning |
|---|---|---|
| `HUMAN_DEMO_TCP_HOST` | `0.0.0.0` | bridge-facing bind address |
| `HUMAN_DEMO_TCP_PORT` | `9000` | bridge-facing port |
| `HUMAN_DEMO_SESSIONS_DIR` | unset | JSONL output directory |
| `HUMAN_DEMO_STALE_AFTER_S` | `10` | UI staleness threshold |
| `HUMAN_DEMO_HISTORY_EVENTS` | `1000` | WebSocket replay buffer |
| `HUMAN_DEMO_ACTIVITY_CLASSES` | `standing,walking,running` | activity bar keys |
| `HUMAN_DEMO_WEIGHT_WINDOW_S` | `5` | weight/collar pairing window |
| `HUMAN_DEMO_CORS_ORIGINS` | `*` | allowed browser origins |
| `HUMAN_DEMO_DEVICES` | unset | role/label registry |

## Not included yet

- Authentication (the stack is localhost-only)
- Server-side activity classification or ML model management
- Recording deletion

## Docker

- service `human-demo-api` (image `human-demo-api:0.3.0`)
- ports `127.0.0.1:8000` (REST/WS) and `127.0.0.1:9000` (bridge)
- InfluxDB stays on `human-demo-influxdb`
- sessions in the `human-demo-sessions` volume
