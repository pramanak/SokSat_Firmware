# Pull and run the Human Demo on a fresh machine

This is the end-to-end runbook for getting the Human Demo stack onto

- the **Ubuntu laptop** used at the competition, and
- a **Windows laptop** kept as a backup.

It covers what to pull, GitHub access, Docker/Bluetooth setup, starting the
stack, verifying telemetry, offline images, updates and demo-day checks.

> The GitHub repository is **private**. You must authenticate before cloning.

---

## 1. What you are pulling

| Item | Value |
|---|---|
| Repository | `https://github.com/pramanak/Collar_Firmware_Human_Demo.git` |
| Demo code lives in | `demo/` |
| Stack | ESP32 collar → BLE → host bridge → API + InfluxDB containers |
| Host ports | 9000 bridge, 8000 API, 18086 InfluxDB |
| Images | `human-demo-api:0.1.0` (built from source), `influxdb:2.7` |

Only this repository is needed. Do **not** clone or point anything at a cattle
production repository, broker or database.

The rest of the repo still contains the STM32 collar firmware
(`Soksat_v1.1/`, `docs/`, `tests/`, `tools/`). The demo does not use it; leave
those folders alone.

### Which branch or tag to check out

| Situation | Checkout |
|---|---|
| PRs #1, #2, #3 and #4 have been merged into `Dev` | `Dev`, or the release tag `demo-v1.0.0` |
| PRs are still open | `DATA-03--Integrate-Human-Demo-Data-Pipeline` (contains COM-01/02, DATA-01 and DATA-03) |
| Only the payload / link / environment layers | `COM-01--...` / `COM-02--...` / `DATA-01--...` |

The branches are **stacked**, so the merge order is:

```
COM-01 → COM-02 → DATA-01 → DATA-03
```

> DATA-03 note: the live API currently exposes `health`, `status`, `activity`
> and `command` endpoints. The judge UI/WebSocket contract is still pending;
> see [pipeline-notes.md](pipeline-notes.md).

For demo day, use a tag rather than a moving branch (see §8).

---

## 2. GitHub access

Pick one method.

### A. GitHub CLI (easiest)

```bash
# Ubuntu
sudo apt install gh        # or follow https://cli.github.com/
gh auth login              # choose HTTPS, authenticate in the browser
gh repo clone pramanak/Collar_Firmware_Human_Demo
```

```powershell
# Windows
winget install --id GitHub.cli
gh auth login
gh repo clone pramanak/Collar_Firmware_Human_Demo
```

### B. HTTPS with a Personal Access Token

Create a fine-grained token with **read** access to this repository, then use
Git Credential Manager when prompted:

```bash
git clone https://github.com/pramanak/Collar_Firmware_Human_Demo.git
```

If Git Credential Manager is unavailable, a token can be embedded in the URL,
but avoid leaving it in shell history:

```bash
git clone "https://<TOKEN>@github.com/pramanak/Collar_Firmware_Human_Demo.git"
```

### C. SSH key

```bash
ssh-keygen -t ed25519 -C "human-demo-laptop"
cat ~/.ssh/id_ed25519.pub      # add it to GitHub → Settings → SSH keys
git clone git@github.com:pramanak/Collar_Firmware_Human_Demo.git
```

Then enter the repository and check out the branch/tag:

```bash
cd Collar_Firmware_Human_Demo
git fetch --all --tags
git checkout DATA-03--Integrate-Human-Demo-Data-Pipeline     # while PRs are open
# or, after merge:
# git checkout Dev
# git checkout demo-v1.0.0
```

Confirm what you have:

```bash
git status
git log -1 --oneline
ls demo
```

You should see `demo/README.md`, `demo/docs/`, `demo/scripts/`,
`demo/docker-compose.yml`, `demo/tools/`.

---

## 3. Ubuntu laptop (primary demo machine)

### 3.1 Packages

```bash
sudo apt update
sudo apt install -y git curl python3 python3-venv bluez
```

### 3.2 Docker Engine + Compose plugin

```bash
curl -fsSL https://get.docker.com | sudo sh

sudo usermod -aG docker "$USER"
newgrp docker             # or log out and back in
docker run --rm hello-world
docker compose version
```

If `docker` still says permission denied, log out and back in so the group
membership applies.

### 3.3 Bluetooth

```bash
sudo systemctl enable --now bluetooth
sudo usermod -aG bluetooth "$USER"
rfkill unblock bluetooth
bluetoothctl show          # must show a powered controller
```

Log out/in after the group change. No pairing is needed: the bridge uses the
BLE NUS service directly.

### 3.4 Clone and check out

Follow §2, then:

```bash
cd Collar_Firmware_Human_Demo
git fetch --all --tags
git checkout DATA-03--Integrate-Human-Demo-Data-Pipeline     # or Dev / demo-v1.0.0
```

### 3.5 Install and pre-flight

```bash
./demo/scripts/install-demo.sh
./demo/scripts/doctor.sh
```

`install-demo.sh` creates `demo/.venv`, installs `bleak`/`pyserial` for the
host bridge, and validates the compose file. It does **not** install Docker for
you; it prints the command if Docker is missing.

### 3.6 Start the stack

```bash
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml ps
```

Expected: `human-demo-influxdb` healthy and `human-demo-api` healthy.

Logs:

```bash
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml logs -f api
```

### 3.7 Start the bridge

With the collar:

```bash
./demo/scripts/bridge.sh
```

Without a collar (replay the committed capture):

```bash
./demo/scripts/bridge.sh --transport replay --replay-file demo/tests/data/replay.frames
```

Serial fallback:

```bash
./demo/scripts/bridge.sh --transport serial --serial-port /dev/ttyUSB0
```

Check the link:

```bash
curl http://127.0.0.1:9100/status | python3 -m json.tool
curl http://127.0.0.1:8000/api/status | python3 -m json.tool
```

### 3.8 Verify data

```bash
./demo/scripts/verify-demo.sh
```

It checks the API status, Influx point counts, session files and the
`human-demo-*` network/volumes.

Influx UI: <http://127.0.0.1:18086>
(user `demo`, password `human-demo-password`, from `demo/.env.demo`).

---

## 4. Windows backup machine

### 4.1 Prerequisites

- Windows 10/11 with WSL2 enabled
- Docker Desktop (Linux containers) **running**
- Git for Windows
- Python 3.12 from python.org, with **“Add python.exe to PATH”** checked
- GitHub CLI (optional, for `gh repo clone`)

```powershell
winget install --id Git.Git
winget install --id Python.Python.3.12
winget install --id GitHub.cli
winget install --id Docker.DockerDesktop
```

Start Docker Desktop and wait until it reports the engine is running.

### 4.2 Clone and check out

```powershell
gh auth login
gh repo clone pramanak/Collar_Firmware_Human_Demo
cd Collar_Firmware_Human_Demo
git fetch --all --tags
git checkout DATA-03--Integrate-Human-Demo-Data-Pipeline
```

### 4.3 Install and pre-flight

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\demo\scripts\install-demo.ps1
.\demo\scripts\doctor.ps1
```

### 4.4 Start, bridge and verify

```powershell
docker compose --env-file demo\.env.demo -f demo\docker-compose.yml up -d --build
docker compose --env-file demo\.env.demo -f demo\docker-compose.yml ps

.\demo\scripts\bridge.ps1
# replay instead:
.\demo\scripts\bridge.ps1 -Transport replay -ReplayFile demo\tests\data\replay.frames

.\demo\scripts\verify-demo.ps1
```

Bluetooth must be switched on in Windows Settings. No pairing is required.

If PowerShell blocks the scripts, the per-session `Set-ExecutionPolicy` above
is enough; do not change the machine-wide policy.

---

## 5. Offline / venue preparation

If the venue has no internet, prepare images on a machine that does.

On a machine with the repo and network:

```bash
docker pull influxdb:2.7
docker pull python:3.12-slim
docker build -f demo/docker/api.Dockerfile -t human-demo-api:0.1.0 demo
docker save influxdb:2.7 python:3.12-slim human-demo-api:0.1.0 -o human-demo-images.tar
```

Copy `human-demo-images.tar` to the demo machine, then:

```bash
docker load -i human-demo-images.tar
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --no-build
```

Check that the image architecture matches the laptop:

```bash
docker image inspect human-demo-api:0.1.0 --format '{{.Architecture}}'
```

`amd64` is expected for both the Windows and Ubuntu laptops. If the laptop is
ARM, rebuild the image on that laptop instead.

### Demo data

Volumes are local to each Docker engine. To move data:

```bash
# on the source machine
./demo/scripts/backup-demo.sh          # writes demo/backups/*.tgz

# on the target machine
docker run --rm -v human-demo-influx-data:/data -v "$PWD/demo/backups":/backup \
  alpine sh -c "cd /data && tar xzf /backup/influx-YYYYmmdd-HHMMSS.tgz"
docker run --rm -v human-demo-sessions:/data -v "$PWD/demo/backups":/backup \
  alpine sh -c "cd /data && tar xzf /backup/sessions-YYYYmmdd-HHMMSS.tgz"
```

---

## 6. Updating the demo machine

```bash
cd Collar_Firmware_Human_Demo
git fetch --all --tags
git checkout Dev              # or the release tag
git pull --ff-only

docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
./demo/scripts/verify-demo.sh
```

If the stack schema or credentials change, read the release notes/commit
messages first; `.env.demo` is versioned with the repo.

---

## 7. Pre-demo checklist

### T-7 days

- [ ] Clone and run on the Ubuntu laptop
- [ ] Clone and run on the Windows backup laptop
- [ ] Replay verification passes on both
- [ ] Real collar connects over BLE and frames reach `/api/status`
- [ ] Serial fallback tested (`/dev/ttyUSB0` / `COMx`)
- [ ] `human-demo-images.tar` saved to USB
- [ ] Baseline session backup taken

### T-1 day

- [ ] `git fetch --tags`, check out the release tag, rebuild, verify
- [ ] Docker Desktop / Docker Engine starts cleanly
- [ ] Bluetooth adapter powered; `bluetoothctl show` / Windows Bluetooth on
- [ ] Collar charged, bridge finds `ESP32-IMU`
- [ ] Influx UI opens on 18086
- [ ] Backup laptop has the same tag and images

### Demo day

- [ ] Start the stack (`up -d`)
- [ ] Start the bridge
- [ ] `verify-demo.sh` / `verify-demo.ps1`
- [ ] Keep the backup laptop and a USB serial cable ready
- [ ] Do not start any cattle stack on the same machine

---

## 8. Release tag (after the PRs merge)

Do this only after PRs #1, #2, #3 and #4 are merged into `Dev`:

```bash
git checkout Dev
git pull --ff-only
git tag -a demo-v1.0.0 -m "Human Demo v1.0.0"
git push origin demo-v1.0.0
```

Both machines then use:

```bash
git fetch --tags
git checkout demo-v1.0.0
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
```

A tag removes the “which branch?” ambiguity on demo day.

---

## 9. Troubleshooting

| Symptom | Fix |
|---|---|
| `Repository not found` / 404 | The repo is private: run `gh auth login` or configure a PAT/SSH key |
| `Permission denied (publickey)` | Add the SSH key to GitHub, or use HTTPS |
| `docker: command not found` | Install Docker Engine (Ubuntu) or start Docker Desktop (Windows) |
| `permission denied ... docker.sock` | `sudo usermod -aG docker $USER`, then log out/in |
| `Cannot connect to the Docker daemon` | Start Docker Desktop / `sudo systemctl start docker` |
| `port is already allocated` | Stop the old stack, or change `HUMAN_DEMO_*_PORT` in `demo/.env` |
| `human-demo-api` unhealthy | `docker compose logs api`; check Influx is healthy first |
| `bleak` / `org.bluez.Error.NotReady` | `rfkill unblock bluetooth`, `systemctl status bluetooth`, add user to `bluetooth` |
| `ESP32-IMU not found` | Collar powered/advertising, within range, no other client connected |
| Influx query empty | Start the bridge or replay first; use a `-10m`/`-24h` range |
| Windows cannot find Bluetooth | Turn Bluetooth on; no pairing needed; use serial fallback |
| `docker compose config` fails | Run from the repo root with `--env-file demo/.env.demo` |
| Scripts blocked on Windows | `Set-ExecutionPolicy -Scope Process Bypass` |

---

## 10. Command reference

```bash
# start / stop the isolated demo stack
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml up -d --build
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml down
docker compose --env-file demo/.env.demo -f demo/docker-compose.yml down -v   # destructive

# status
curl http://127.0.0.1:9100/status
curl http://127.0.0.1:8000/api/status

# bridge variants
./demo/scripts/bridge.sh
./demo/scripts/bridge.sh --transport replay --replay-file demo/tests/data/replay.frames
./demo/scripts/bridge.sh --transport serial --serial-port /dev/ttyUSB0

# verify / backup / reset
./demo/scripts/verify-demo.sh
./demo/scripts/backup-demo.sh
./demo/scripts/reset-demo.sh

# tests (no hardware)
python -m pip install -r demo/tests/requirements-dev.txt
python -m unittest discover -s demo/tests
```

Windows: replace `./demo/scripts/foo.sh` with `.\demo\scripts\foo.ps1` and
use `/` or `\` consistently.
