# Soksat Human Demo

ESP32 collar + MPU6050/MLX90632, plus an ESP32 weight station + HX711, over
BLE → host bridge → Docker API → InfluxDB + JSONL sessions.

The demo runs on a **dedicated Docker environment** and never touches the
cattle production stack. The host bridge is native because Docker cannot reach
the Bluetooth adapter.

## Quick start

```bash
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout DATA-03--Integrate-Human-Demo-Data-Pipeline    # while the PRs are open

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
git checkout DATA-03--Integrate-Human-Demo-Data-Pipeline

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

## What to pull

| Situation | Use |
|---|---|
| The three PRs are merged | `Dev` or tag `demo-v1.0.0` |
| The PRs are still open | `DATA-03--Integrate-Human-Demo-Data-Pipeline` (contains COM-01/02, DATA-01, DATA-03) |
| Only the payload or link layer | `COM-01--...` / `COM-02--...` / `DATA-01--...` |

The repository is **private**; authenticate with `gh auth login`, a Personal
Access Token, or an SSH key. See the deployment runbook.

## Docs

| Document | Contents |
|---|---|
| [data-pipeline.md](docs/data-pipeline.md) | End-to-end acquisition → communication → preprocessing → storage → monitoring → security |
| [deploy-from-github.md](docs/deploy-from-github.md) | Fresh Ubuntu/Windows machine, auth, offline images, demo-day checklist |
| [demo-vm.md](docs/demo-vm.md) | Docker environment, ports, volumes, isolation, backup/rollback |
| [pipeline-notes.md](docs/pipeline-notes.md) | Live API (health/status/activity/command); UI contract pending |
| [communication.md](docs/communication.md) | BLE choice, bridge topology, status/reconnect |
| [telemetry-payload.md](docs/telemetry-payload.md) | COM-01 frame contract |

## Layout

```
demo/
├── docs/                  payload, communication, Docker, deployment
├── docker/                ingest Dockerfile
├── src/                   ESP32 firmware (PlatformIO)
├── lib/mlx90632/          MLX90632 driver + Arduino Wire shim
├── server/app/payload.py  frame codec
├── server/app/live.py     TCP pipeline + live state
├── server/app/main.py     FastAPI endpoints
├── tools/                 bridge.py, receiver.py, Influx/session writers
├── scripts/               install, doctor, verify, backup, reset, bridge
├── tests/                 codec, communication, storage, deployment tests
├── docker-compose.yml     human-demo stack
└── .env.demo              demo-only ports and credentials
```

The rest of the repository (`Soksat_v1.1/`, `docs/`, `tests/`, `tools/`) is the
STM32 collar firmware and is not used by the demo.

## Build and identity

The first PlatformIO env is the ESP32-C3 Super Mini used by the demo:

```bash
pio run -t upload
pio device monitor
```

The classic ESP32 board is still available as `-e esp32dev`. C3 pins: I2C
**SDA GPIO4 / SCL GPIO5**, LED **GPIO8 active-low** (`demo/src/board.h`).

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
protocol, JSONL sessions and compose isolation. No collar hardware is needed.

## Status

- COM-01 — telemetry payload (PR #1)
- COM-02 — wireless communication (PR #2, stacked on #1)
- DATA-01 — dedicated Docker environment (PR #3, stacked on #2)
- DATA-03 — live API integration (PR #4, stacked on #3; UI contract pending)

Merge order is #1 → #2 → #3 → #4, then tag `demo-v1.0.0` for demo day.
