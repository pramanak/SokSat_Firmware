# Human Demo IoT Data Pipeline

**REP-07** — how data moves from the Soksat Human Demo collar through
communication, preprocessing, storage and monitoring.

This document covers the Human Demo pipeline only. The cattle production
pipeline is outside this boundary and is never contacted by any component
described here.

## 1. System overview

```mermaid
flowchart LR
    subgraph Collar["ESP32-S3 collar + scale"]
        MPU["MPU6050<br/>25 Hz"] --> FW["Firmware<br/>frame encoder"]
        NTC["NTC 10k<br/>1 Hz"] --> FW
        HX["HX711 + load cell<br/>10 SPS"] --> SCALEFW["Scale firmware<br/>frame encoder"]
        FW --> BLE["BLE NUS<br/>notify / write"]
        SCALEFW --> BLE
        FW --> LED["Status LED<br/>heartbeat / beacon"]
    end

    BLE --> BRIDGE["Host bridge<br/>bleak / pyserial"]
    BRIDGE -->|"TCP 9000"| API["human-demo-api<br/>FastAPI"]
    API -->|"line protocol"| INFLUX[("InfluxDB 2.7<br/>bucket human-demo")]
    API -->|"JSONL"| SESS[("human-demo-sessions<br/>volume")]
    API -->|"REST 8000"| CONSUMER["Downstream consumer<br/>/api/live, /api/status, /docs"]
    API -->|"WS /ws/live"| UI["Judge UI<br/>live telemetry"]
    CLASSIFIER["Activity producer<br/>UI / classifier"] -->|"POST /api/activity"| API
```

| Stage | Component | Transport / format | Rate | Destination |
|---|---|---|---|---|
| Acquisition | ESP32-S3 + MPU6050 + NTC 10k | I2C/ADC sensors, binary COM-01 frames | 25 Hz IMU, 1 Hz temp/status | BLE notify, USB serial |
| Acquisition | ESP32 + HX711 + load cell | 24-bit ADC, binary COM-01 weight frames | 10 SPS, stable + 1 Hz | BLE notify, USB serial |
| Link | Host bridge | BLE NUS or serial → TCP | continuous | `human-demo-api:9000` |
| Processing | `human-demo-api` | Python, `payload.FrameStream` | per frame | state + storage |
| Storage | InfluxDB + JSONL | line protocol, JSONL | per frame/activity | Docker volumes |
| Monitoring | bridge/API status, logs, LED | HTTP JSON, container logs | 1 Hz / on change | operators |

## 2. Data acquisition

### Sensors

| Signal | Sensor | Configuration | Output |
|---|---|---|---|
| Acceleration | MPU6050 | ±2 g, 16384 counts/g, DLPF 20 Hz | `ax`, `ay`, `az` |
| Rotation | MPU6050 | ±250 dps, 131 counts/dps | `gx`, `gy`, `gz` |
| Ambient temperature | NTC 10k 1% | 10k divider to 3V3, 100nF filter, ADC1 | `ambient_c` (0.01 °C) |
| LED / beacon state | firmware | — | `led_state`, flash counters |
| Battery | firmware | 0 when no ADC is fitted | `battery_mv` |

The MPU6050 is sampled at **25 Hz** and batched into **17 rows** per frame,
which is 680 ms of data. If fewer than 17 rows are held and no sample arrives
for 1 s, the firmware flushes a partial batch. The NTC is read once per
second by a dedicated FreeRTOS task, so the 16-sample ADC filter never stalls
the 25 Hz sampler.

### Frame contract

All frames share the COM-01 25-byte header: magic `0xA5`, version, type, flags,
6-byte device MAC, per-type sequence, Unix-ms send timestamp, uptime, body
length and CRC-16/CCITT-FALSE.

| Type | Name | Frame size | Cadence | Key fields |
|---|---|---|---|---|
| `0x01` | IMU | 234 B | every 17 samples (680 ms) | `tick`, 17 × (`ax`,`ay`,`az`,`gx`,`gy`,`gz`) |
| `0x02` | Temperature | 32 B | 1 Hz | `ambient_c` (NTC), `object_c` (legacy), `sensor_status` |
| `0x03` | Status / LED | 37 B | on change + 1 Hz | `led_state`, beacon flags, flash counters, battery, error |
| `0x04` | Weight | 36 B | stable change + 1 Hz | `weight_g`, `raw_counts`, stable/calibrated/overload |

The complete byte layout is in
[telemetry-payload.md](telemetry-payload.md).

### Identity and time

- `device_id` is the ESP32 eFuse WiFi-STA MAC, so frames are attributable
  without a payload-level device ID. The collar and the weight station have
  different MACs, which is how the server tells them apart.
- The server derives each device's **DevEUI** from the MAC as
  `mac[0:3] FF FE mac[3:6]` (e.g. `3076f5fffef4187a`) and reports it in the
  frame header, `/api/status`, and the Influx `dev_eui` tag. It is derived, not
  sent on the wire, so the payload does not change.
- An optional `HUMAN_DEMO_DEVICES` JSON registry attaches `role` and `label`
  to known DevEUIs (`demo/devices.example.json`).
- `timestamp` is the Unix-ms time at send. The bridge sends `TIME:<unix_ms>`
  on every connection; the firmware stores a `millis()` offset. Before the
  first sync the timestamp is `0` and `TIME_VALID` is clear.
- Sequence numbers are per frame type and wrap at 65536, which lets the
  receiver count lost frames per stream.

### Commands

ASCII, newline-terminated commands travel back to the collar over BLE RX or
USB serial:

| Command | Effect |
|---|---|
| `PRED:<label>` | one-shot LED gesture for the predicted activity |
| `BEACON:<n>` | n flashes per burst, repeated for 60 s |
| `TIME:<unix_ms>` | set the timestamp offset |
| `TARE` | zero the weight station |
| `CAL:<grams>` | calibrate the weight station with a known mass |

## 3. Communication

### Collar to host

The collar exposes the Nordic UART Service:

| Role | UUID |
|---|---|
| service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| RX (host → collar) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
| TX (collar → host) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

It advertises as `ESP32-IMU`, requests MTU 247 and re-advertises 500 ms after
a disconnect. A 234-byte IMU frame fits one notification at MTU ≥ 237; below
that the firmware uses a one-byte chunk envelope (`0x01` start, `0x02`
continuation). Frames are also emitted on USB serial as raw `0xA5` frames.

### Host bridge

`demo/tools/bridge.py` runs **natively on the host**, because Docker cannot
access the Bluetooth adapter on Windows or Linux. It:

- scans for `ESP32-IMU`, connects and subscribes to TX;
- reassembles BLE chunks and validates magic/version/length/CRC;
- forwards raw frames over TCP to the API on port 9000;
- relays newline commands from the API back to BLE RX or serial;
- reconnects with 1→10 s backoff and marks the link `stale` after 5 s without
  a frame;
- exposes `GET /status` and `POST /command` on port 9100;
- supports `--transport serial` and `--transport replay`.

The bridge is described in more detail in [communication.md](communication.md).

## 4. Preprocessing

Preprocessing happens in `human-demo-api` and is deliberately small and
deterministic:

1. **Framing** — `payload.FrameStream` scans for `0xA5`, waits for
   `25 + body_len + 2` bytes and resynchronises after malformed input.
2. **Validation** — magic, protocol version, frame type, body length and
   CRC-16/CCITT-FALSE are checked. Bad frames increment `crc_errors` or
   `malformed` and are not forwarded or stored.
3. **Unit conversion** — raw counts become engineering units:
   - accelerometer: counts / 16384 → **g**
   - gyroscope: counts / 131 → **dps**
   - temperature: counts / 100 → **°C**
4. **IMU expansion** — a 17-row frame becomes 17 samples on a 40 ms grid. The
   newest row's `tick` is explicit; older rows are implied.
5. **Accounting** — per-type sequence numbers are tracked; gaps are counted
   per stream. The latest IMU/temperature/status frame is kept in memory for
   `/api/status`, and the rate/last-frame age are derived from arrival times.
6. **Storage emission** — every valid frame is written to InfluxDB and the
   active JSONL session.
7. **Activity integration** — activity results produced by the UI/classifier
   are posted to `POST /api/activity`. The API validates the label and
   confidence, returns the result in `/api/status`, writes it to
   `human_demo_activity` and appends it to the session JSONL.

Weight frames (type `0x04`) go through the same framing/validation path. The
API keeps the latest frame per `device_id` and pairs the newest weight with the
newest collar temperature/IMU frame that is within
`HUMAN_DEMO_WEIGHT_WINDOW_S` (5 s by default). `/api/status` reports the result
under `weight_pairing` (`paired`, `delta_s`, `window_s`); weight is always
stored, paired or not.

No sensor fusion, server-side calibration or filtering is applied; the data
stored is the decoded sensor stream plus any external activity result.

## 5. Storage

### InfluxDB

- Image: `influxdb:2.7`, container `human-demo-influxdb`
- Org/bucket: `human-demo`, demo-only token from `demo/.env.demo`
- Host UI/API: `127.0.0.1:18086`
- Retention: `0` (keep all demo data until reset)

| Measurement | Tags | Fields |
|---|---|---|
| `human_demo_imu` | `device_id`, `dev_eui` | `sequence`, `uptime_ms`, `sample`, `tick`, `ax_g`, `ay_g`, `az_g`, `gx_dps`, `gy_dps`, `gz_dps` |
| `human_demo_temperature` | `device_id`, `dev_eui` | `sequence`, `uptime_ms`, `ambient_c`, `object_c`, `temperature_c`, `sensor`, `ambient_valid`, `object_valid`, `overflow` |
| `human_demo_status` | `device_id`, `dev_eui` | `sequence`, `uptime_ms`, `led_state`, `beacon_active`, `campaign_running`, `flashes_total`, `flashes_remaining`, `battery_mv`, `error_code` |
| `human_demo_weight` | `device_id`, `dev_eui` | `sequence`, `uptime_ms`, `weight_g`, `raw_counts`, `stable`, `calibrated`, `overload` |
| `human_demo_activity` | `device_id`, `dev_eui`, `label`, `source` | `confidence`, `detail` (JSON string) |

IMU points use one point per row, 40 ms apart, so the original 25 Hz time grid
is preserved.

### JSONL sessions

One file per bridge connection is written to the `human-demo-sessions`
volume at `/data/sessions`:

```json
{"received_at": 1795537208.1, "frame": {"header": {"type_name": "imu"}, "rows": []}}
{"received_at": 1795537208.6, "type": "activity", "device_id": "3076f5f4187a", "activity": {"label": "walking", "confidence": 0.87}}
```

The files are an independent replay/audit artifact and are not required for
the live API. They are exposed through `GET /api/sessions`,
`GET /api/sessions/{name}`, `GET /api/sessions/{name}/records` and
`GET /api/sessions/{name}/download`; see
[live-contract.md](live-contract.md).

### Volumes and lifecycle

| Volume | Contents |
|---|---|
| `human-demo-influx-data` | InfluxDB data |
| `human-demo-influx-config` | InfluxDB configuration |
| `human-demo-sessions` | JSONL session files |

`backup-demo.sh` archives the Influx and session volumes; `reset-demo.sh`
removes them with confirmation. Both operate only on `human-demo-*` resources.

## 6. Monitoring and logging

| Signal | Where | Meaning |
|---|---|---|
| Bridge state | `GET :9100/status` | `connected` / `scanning` / `disconnected` / `stale` |
| Frames forwarded | bridge status | frames sent to the API |
| CRC / malformed | bridge and API status | rejected frames |
| Sequence gaps | bridge and API status | lost frames per type |
| Last frame age | bridge and API status | liveness |
| Reconnects | bridge status | BLE/TCP recovery count |
| API health | `GET :8000/api/health` | container health |
| API status | `GET :8000/api/status` | link, devices, latest telemetry, weight pairing, activity, storage, freshness |
| Live dashboard | `GET :8000/` | Khmer UI: activity, NTC, motion, rotation, weight, stale banner |
| Live snapshot | `GET :8000/api/live` | flat UI snapshot: activity, NTC temperature, motion, weight, freshness |
| Live stream | `WS :8000/ws/live` | frame/activity/link events, replay and kind filters |
| Recordings | `GET :8000/api/sessions` | JSONL sessions, metadata, records and download |
| API docs | `GET :8000/docs` | OpenAPI for downstream consumers |
| Container logs | `docker compose logs api` / `logs influxdb` | processing and Influx errors |
| LED | collar | heartbeat, MPU error, prediction, beacon |

Operational helpers:

- `demo/scripts/doctor.sh` / `.ps1` — Docker, ports, Python, Bluetooth, API
- `demo/scripts/verify-demo.sh` / `.ps1` — API status, Influx counts, sessions, isolation
- Influx queries through the container or the HTTP API

## 7. Security measures

| Control | Implementation |
|---|---|
| Repository access | Private GitHub repository with per-user authentication |
| Demo credentials | Demo-only Influx org/bucket/token/password in `demo/.env.demo` |
| Network exposure | Published ports bind to `127.0.0.1` only |
| Isolation | Dedicated `human-demo` compose project, network and volumes; no cattle credentials or endpoints |
| Input validation | Frame magic/version/length/CRC, Pydantic request models, allowed command prefixes |
| Command surface | Only `PRED:`, `BEACON:`, `TIME:`, `TARE`, `CAL:`, `SCALE:` and `COLLAR:` are forwarded to the collar |
| CORS | Configurable through `HUMAN_DEMO_CORS_ORIGINS` (local demo default `*`) |
| Device identity | eFuse MAC used as the frame/device ID |
| Data separation | Demo Influx bucket and `human-demo-sessions` volume are separate from cattle storage |

## 8. End-to-end walkthrough

### One IMU sample

```mermaid
sequenceDiagram
    participant S as MPU6050
    participant F as ESP32 firmware
    participant B as Host bridge
    participant A as human-demo-api
    participant I as InfluxDB
    participant J as JSONL session

    S->>F: ax..gz every 40 ms
    F->>F: batch 17 rows, encode type 0x01 + CRC
    F->>B: BLE notify (one frame or chunks)
    B->>B: reassemble, validate CRC
    B->>A: TCP raw frame
    A->>A: parse, scale to g/dps, update counters/state
    A->>I: 17 line-protocol points
    A->>J: frame record
```

### One activity result

1. The UI/classifier produces a result, e.g. `walking`, confidence `0.87`.
2. It sends `POST /api/activity` with `label`, `confidence`, optional
   `probs`/`metrics`, `source` and optional `device_id`.
3. The API validates the body, stores the result in memory, writes
   `human_demo_activity` and appends an activity record to the session JSONL.
4. `GET /api/status` returns the result under `activity` for downstream
   consumers.

### Loss and reconnection

- BLE drop: the collar re-advertises after 500 ms; the bridge scans again with
  1→10 s backoff and reconnects. It sends `TIME` on the new connection.
- TCP drop: the bridge reconnects to the API; frames that arrive while the
  receiver is down are dropped and counted.
- No frames for 5 s: the bridge marks the link `stale`; the next frame clears
  it.
- The API keeps the last telemetry and counters, so `/api/status` still shows
  the last known values after a disconnect.

## 9. References

| Document | Contents |
|---|---|
| [telemetry-payload.md](telemetry-payload.md) | COM-01 frame contract, fields, CRC, chunking |
| [communication.md](communication.md) | BLE choice, bridge topology, reconnect policy |
| [demo-vm.md](demo-vm.md) | Docker stack, ports, volumes, isolation, backup |
| [pipeline-notes.md](pipeline-notes.md) | API endpoints and activity integration |
| [deploy-from-github.md](deploy-from-github.md) | Fresh-machine setup, offline images, demo-day checklist |

## 10. Definition of Done mapping

| REP-07 requirement | Where |
|---|---|
| Data acquisition documented | §2 sensors, frame contract, identity/time, commands |
| Preprocessing documented | §4 framing, validation, units, expansion, accounting, activity integration |
| Storage documented | §5 Influx schema, JSONL sessions, volumes/lifecycle |
| Monitoring/logging documented | §6 status endpoints, logs, scripts, LED |
| Security measures documented | §7 access, credentials, binding, isolation, validation, command surface |
| Data flow clearly explained | §1 overview, stage table, §8 walkthroughs |
