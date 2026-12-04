# Soksat Human Demo

ESP32-S3-Zero collar + MPU6050/NTC 10k, plus an ESP32 weight station + HX711,
over BLE → host bridge → Docker API → InfluxDB + JSONL sessions.

The demo runs on a **dedicated Docker environment** and never touches the
cattle production stack. The host bridge is native because Docker cannot reach
the Bluetooth adapter.

## Quick start

```bash
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout Dev

./demo/scripts/install-demo.sh
./demo/scripts/doctor.sh
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
./demo/scripts/bridge.sh --scale
./demo/scripts/verify-demo.sh
```

Windows:

```powershell
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout Dev

.\demo\scripts\install-demo.ps1
.\demo\scripts\doctor.ps1
docker compose --env-file demo\.env.demo -f demo\docker-compose.yml up -d --build
.\demo\scripts\bridge.ps1 -Scale
.\demo\scripts\verify-demo.ps1
```

No collar? Replay the committed capture:

```bash
./demo/scripts/bridge.sh --transport replay --replay-file demo/tests/data/replay.frames
```

Open **http://127.0.0.1:8000/** for the live dashboard (NTC, activity,
motion, rotation, weight) or **http://127.0.0.1:8000/docs** for the API.

## What to pull

| Situation | Use |
|---|---|
| Current demo | `Dev` or tag `demo-v1.0.0` |

The repository is **private**; authenticate with `gh auth login`, a Personal
Access Token, or an SSH key. See the deployment runbook.

## Docs

| Document | Contents |
|---|---|
| [data-pipeline.md](docs/data-pipeline.md) | End-to-end acquisition → communication → preprocessing → storage → monitoring → security |
| [deploy-from-github.md](docs/deploy-from-github.md) | Fresh Ubuntu/Windows machine, auth, offline images, demo-day checklist |
| [demo-vm.md](docs/demo-vm.md) | Docker environment, ports, volumes, isolation, backup/rollback |
| [pipeline-notes.md](docs/pipeline-notes.md) | Live API, WebSocket stream, activity and command endpoints |
| [live-contract.md](docs/live-contract.md) | WebSocket/JSON contract and session recording API |
| [communication.md](docs/communication.md) | BLE choice, bridge topology, status/reconnect |
| [telemetry-payload.md](docs/telemetry-payload.md) | COM-01 frame contract |

## Layout

```
demo/
├── docs/                  payload, communication, Docker, deployment
├── docker/                ingest Dockerfile
├── src/                   ESP32-S3 firmware (PlatformIO)
├── src/ntc_sensor.*       NTC thermistor driver
├── server/app/payload.py  frame codec
├── server/app/live.py     TCP pipeline, live state, WebSocket event bus
├── server/app/main.py     FastAPI endpoints
├── server/app/sessions.py JSONL recording index
├── web/                   live dashboard (index.html, styles.css, app.js)
├── tools/                 bridge.py, activity.py, receiver.py, Influx/session writers
├── scripts/               install, doctor, verify, backup, reset, bridge, activity
├── tests/                 codec, communication, storage, deployment tests
├── docker-compose.yml     human-demo stack
└── .env.demo              demo-only ports and credentials
```

The rest of the repository (`Soksat_v1.1/`, `docs/`, `tests/`, `tools/`) is the
STM32 collar firmware and is not used by the demo.

## Build and identity

The default PlatformIO env is the **ESP32-S3-Zero** used by the demo:

```bash
pio run -t upload
pio device monitor
```

The Zero has no USB-UART bridge: hold **BOOT** (GPIO0) while plugging in the
USB-C cable for the first flash. Pins (`demo/src/board.h`): I2C **SDA GPIO8 /
SCL GPIO9**, NTC **GPIO1** (ADC1_CH0), onboard WS2812 **GPIO21**.

The boot log prints the MAC and the derived DevEUI:

```
Soksat Human Demo collar 30:76:F5:F4:18:7A
DevEUI 3076F5FFFEF4187A
```

Each device is identified by its eFuse MAC. The API derives an 8-byte DevEUI
(`mac[0:3] FF FE mac[3:6]`) and exposes it in `/api/status`, the bridge status
and the Influx `dev_eui` tag; the frame layout is unchanged. Copy
`demo/devices.example.json` and set `HUMAN_DEMO_DEVICES=<path>` to attach a
`role`/`label` to known DevEUIs.

## Tests

```bash
python -m pip install -r demo/tests/requirements-dev.txt
python -m unittest discover -s demo/tests
```

Covers the frame codec, BLE chunking, bridge/receiver loopback, Influx line
protocol, JSONL sessions, WebSocket streaming, recording endpoints, the
dashboard mount and compose isolation. No collar hardware is needed.

```bash
cd demo/tests
python -m unittest discover -s .
```

## Activity classification

The collar streams raw IMU and the API only stores/broadcasts activity
results. The host-side estimator in `tools/activity.py` fills that gap: it
classifies standing / walking / running over a 2 s window and posts to
`/api/activity`. It is a rule-based port of the legacy `pramanak/test`
pipeline, so no model training is needed.

```powershell
.\demo\scripts\activity.ps1 -Led
```

`-Led` also sends `PRED:<label>` so the collar LED blinks with the prediction.
Thresholds, metrics and the validation captures are in
[docs/activity.md](docs/activity.md).

## Status

- COM-01 — telemetry payload
- COM-02 — wireless communication
- DATA-01 — dedicated Docker environment
- DATA-03 — live API, WebSocket stream and JSONL recordings (contract `1.0`)
- Live dashboard — NTC, activity, motion, rotation and weight at `/`

The judge UI can bind to `GET /api/live`, `WS /ws/live` and the session
endpoints; the bundled dashboard is the reference implementation. See
[live-contract.md](docs/live-contract.md).
