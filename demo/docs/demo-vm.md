# Human Demo Docker environment (the “VM”)

DATA-01 sets up the dedicated environment for Human Demo telemetry. “VM” here
means the **isolated Docker stack**, not a hypervisor virtual machine: a
separate compose project, network, volumes, credentials and host ports that
never touch the cattle production environment.

> Setting up a fresh machine? Start with [`../README.md`](../README.md) and the
> full [deploy-from-github.md](deploy-from-github.md) runbook (GitHub access,
> Ubuntu/Windows setup, offline images, demo-day checklist).

## Architecture

```
collar ──BLE──▶ tools/bridge.py (host)
                    │ TCP 127.0.0.1:9000
                    ▼
        human-demo-api (container)
          ├─ decodes COM-01 frames
          ├─ latest telemetry + link state
          ├─ writes human-demo-sessions/*.jsonl
          ├─ writes InfluxDB line protocol
          └─ REST API on :8000 (activity results, commands)
                    │ http://influxdb:8086
                    ▼
        human-demo-influxdb (container, volume-backed)
```

The bridge stays on the host because Docker cannot access the Bluetooth
adapter. Only the API and InfluxDB run in containers.

## Services, ports and volumes

| Item | Value | Purpose |
|---|---|---|
| compose project | `human-demo` | separate from any cattle project |
| network | `human-demo-net` | demo-only bridge network |
| API container | `human-demo-api` | ingest + live state + REST |
| InfluxDB container | `human-demo-influxdb` | time-series store |
| volume | `human-demo-influx-data` | InfluxDB data |
| volume | `human-demo-influx-config` | InfluxDB config |
| volume | `human-demo-sessions` | JSONL session files |
| host port | `127.0.0.1:9000` | bridge → API |
| host port | `127.0.0.1:8000` | API (`/api/health`, `/api/status`, `/docs`) |
| host port | `127.0.0.1:18086` | InfluxDB UI/API (debug only) |

Ports can be changed in `demo/.env.demo`; the compose file never exposes a
service on `0.0.0.0` by default.

## Prerequisites

**Ubuntu demo laptop**

- Ubuntu 22.04/24.04
- Docker Engine 24+ with the Compose plugin
- Python 3.12 + `python3-venv`
- BlueZ (`bluez`, `bluetooth` service) and a working adapter
- `git`

**Windows development machine**

- Docker Desktop (Linux containers) running
- Python 3.12
- Bluetooth adapter

## Install

Use the full [deploy-from-github.md](deploy-from-github.md) runbook for a fresh
machine (authentication, Docker/BlueZ setup, offline images). The short version:

```bash
# Ubuntu
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
git checkout DATA-01--Set-Up-Human-Demo-VM   # or Dev / demo-v1.0.0
./demo/scripts/install-demo.sh      # checks Docker, creates host venv, installs host deps
./demo/scripts/doctor.sh            # pre-flight checks
```

```powershell
# Windows
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
cd Collar_Firmware_Human_Demo
.\demo\scripts\install-demo.ps1
.\demo\scripts\doctor.ps1
```

Neither install script silently installs Docker. If Docker is missing, it
prints the official install command and exits.

## Run

```bash
# start the isolated stack
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml ps

# start the host bridge (creates demo/.venv on first run)
./demo/scripts/bridge.sh

# without a collar: replay the committed capture
./demo/scripts/bridge.sh --transport replay --replay-file demo/tests/data/replay.frames
```

Windows equivalents:

```powershell
docker compose --env-file demo\.env.demo -f demo\docker-compose.yml up -d --build
.\demo\scripts\bridge.ps1
.\demo\scripts\bridge.ps1 -Transport replay -ReplayFile demo\tests\data\replay.frames
```

## What is stored

InfluxDB bucket `human-demo` (demo-only credentials):

| Measurement | Fields |
|---|---|
| `human_demo_imu` | `ax_g`, `ay_g`, `az_g`, `gx_dps`, `gy_dps`, `gz_dps`, `sample`, `tick`, `sequence`, `uptime_ms` |
| `human_demo_temperature` | `ambient_c`, `object_c`, `ambient_valid`, `object_valid`, `overflow`, `sequence` |
| `human_demo_status` | `led_state`, `beacon_active`, `campaign_running`, `flashes_total`, `flashes_remaining`, `battery_mv`, `error_code`, `sequence` |
| `human_demo_activity` | externally supplied activity result (`label`/`source` tags, `confidence`, `detail`) |

Every point is tagged with `device_id`. IMU rows are one point each, 40 ms
apart, so the time-series preserves the 25 Hz sample grid.

Sessions are JSONL: one file per bridge connection in the
`human-demo-sessions` volume, each line `{received_at, frame}` with the whole
decoded frame. They are an independent replay/rollback artifact.

## Verify

```bash
./demo/scripts/verify-demo.sh
```

The script checks:

1. API `/api/status` responds and lists the link
2. InfluxDB answers a count query
3. at least one session file exists after traffic
4. the compose project/network/volumes are the `human-demo-*` ones

Manual queries:

```bash
curl http://127.0.0.1:8000/api/status
curl http://127.0.0.1:8000/docs
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml \
  exec -T influxdb influx query \
  'from(bucket:"human-demo") |> range(start:-10m) |> count()' \
  --org human-demo --token human-demo-token
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml \
  exec -T api ls -l /data/sessions
```

## Isolation guarantees

- Compose project `human-demo`; containers, network and volumes all named
  `human-demo-*`.
- Demo-only org/bucket/token in `.env.demo`; nothing references cattle
  brokers, databases or credentials.
- InfluxDB is published on host port **18086**, not the usual 8086, so a
  cattle Influx can keep 8086.
- The API service only talks to `influxdb:8086` on `human-demo-net`.
- `tests/test_deployment.py` asserts the names and rejects `cattle`, `prod`,
  `mqtt` and `lora` references in the compose file.
- `docker compose ... down` stops only this project; `down -v` removes only
  `human-demo-*` volumes.

Check separation:

```bash
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml ps
docker network ls | grep human-demo
docker volume ls | grep human-demo
```

## Backup and rollback

```bash
./demo/scripts/backup-demo.sh      # tar the Influx and session volumes into demo/backups/
./demo/scripts/reset-demo.sh       # requires confirmation; down -v for this project only
```

Code rollback: check out the previous commit/tag and rebuild:

```bash
git checkout <previous-commit>
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
```

The API image is tagged `human-demo-api:0.3.0`; bump the tag when the API code
changes so an older image remains available for rollback.

## Troubleshooting

| Symptom | Check |
|---|---|
| `docker compose` cannot reach the engine | Start Docker Desktop / `sudo systemctl start docker` |
| API stays unhealthy | `docker compose logs api`; check Influx health first |
| bridge cannot reach the API | API port 9000 published? `docker compose ps` |
| `/api/status` unreachable | API port 8000 published? `docker compose ps` |
| `bleak` permission error on Ubuntu | `sudo usermod -aG bluetooth $USER`, log out/in |
| Influx query returns nothing | run replay/live first; check `/api/status` `storage.influx.points` |
| port already in use | change `HUMAN_DEMO_*_PORT` in `demo/.env` |

## Acceptance checklist (DATA-01)

- [ ] `docker compose ... up -d --build` starts `human-demo-influxdb` and `human-demo-api`, both healthy
- [ ] `human-demo-net`, `human-demo-influx-data`, `human-demo-sessions` exist
- [ ] bridge connects to 9000 and `/api/status` shows frames/counts
- [ ] InfluxDB contains `human_demo_imu`, `human_demo_temperature`, `human_demo_status` points
- [ ] `POST /api/activity` is visible in `/api/status` and written to Influx
- [ ] at least one JSONL session file exists
- [ ] no cattle project/network/volume is referenced or modified
- [ ] `tests/test_deployment.py` passes
- [ ] configuration is reproducible from a clean clone on the Ubuntu laptop

Activity classification is pipeline-owned and is not part of this stack yet;
it arrives with the COM-03 pipeline task.
