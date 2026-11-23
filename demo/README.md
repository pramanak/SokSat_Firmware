# Soksat Human Demo

ESP32 collar + MPU6050/MLX90632 → BLE → host bridge → Docker ingest →
InfluxDB + JSONL sessions.

The demo runs on a **dedicated Docker environment** and never touches the
cattle production stack. The host bridge is native because Docker cannot reach
the Bluetooth adapter.

## Quick start

```bash
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout DATA-01--Set-Up-Human-Demo-VM     # while the PRs are open

./demo/scripts/install-demo.sh
./demo/scripts/doctor.sh
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
./demo/scripts/bridge.sh
./demo/scripts/verify-demo.sh
```

Windows:

```powershell
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout DATA-01--Set-Up-Human-Demo-VM

.\demo\scripts\install-demo.ps1
.\demo\scripts\doctor.ps1
docker compose --env-file demo\.env.demo -f demo\docker-compose.yml up -d --build
.\demo\scripts\bridge.ps1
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
| The PRs are still open | `DATA-01--Set-Up-Human-Demo-VM` (contains COM-01/02/DATA-01) |
| Only the payload or link layer | `COM-01--...` / `COM-02--...` |

The repository is **private**; authenticate with `gh auth login`, a Personal
Access Token, or an SSH key. See the deployment runbook.

## Docs

| Document | Contents |
|---|---|
| [deploy-from-github.md](docs/deploy-from-github.md) | Fresh Ubuntu/Windows machine, auth, offline images, demo-day checklist |
| [demo-vm.md](docs/demo-vm.md) | Docker environment, ports, volumes, isolation, backup/rollback |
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
├── tools/                 bridge.py, receiver.py, Influx/session writers
├── scripts/               install, doctor, verify, backup, reset, bridge
├── tests/                 codec, communication, storage, deployment tests
├── docker-compose.yml     human-demo stack
└── .env.demo              demo-only ports and credentials
```

The rest of the repository (`Soksat_v1.1/`, `docs/`, `tests/`, `tools/`) is the
STM32 collar firmware and is not used by the demo.

## Tests

```bash
python -m unittest discover -s demo/tests
```

Covers the frame codec, BLE chunking, bridge/receiver loopback, Influx line
protocol, JSONL sessions and compose isolation. No collar hardware is needed.

## Status

- COM-01 — telemetry payload (PR #1)
- COM-02 — wireless communication (PR #2, stacked on #1)
- DATA-01 — dedicated Docker environment (PR #3, stacked on #2)

Merge order is #1 → #2 → #3, then tag `demo-v1.0.0` for demo day.
