# Human Demo wireless communication

**COM-02** — direct local wireless link between the ESP32 collar (and the
ESP32 weight station) and the Human Demo VM. The demo does **not** use the
LoRaWAN gateway chain.

## Decision: BLE over a native host bridge

| Option | Throughput | Range | Setup at venue | Verdict |
|---|---|---|---|---|
| BLE (NUS) | ~3.3 kbit/s needed, BLE has far more | 10–30 m typical, +9 dBm helps | laptop Bluetooth only, no AP | **chosen** |
| Wi-Fi / MQTT | plenty | depends on AP | needs AP, credentials, IPs | rejected for the demo |
| USB serial | plenty | cable length | tethered collar | fallback only |

The collar streams ~413 B/s (IMU every 680 ms, temperature and status at 1 Hz),
so BLE has a wide margin. The link uses the Nordic UART Service:

| Role | UUID |
|---|---|
| service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| RX (host → collar) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
| TX (collar → host) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

The device advertises as `ESP32-IMU` and re-advertises 500 ms after a
disconnect. The weight station uses the same service and frame format and
advertises as `ESP32-SCALE`; the bridge can hold both links at once
(`--scale`).

## Topology

**Windows development machine**

```
collar ──BLE──▶ tools/bridge.py (Windows host, bleak / WinRT)
scale  ──BLE──▶     │ TCP 127.0.0.1:9000
                    ▼
              receiver container (Docker Desktop)
```

**Ubuntu demo laptop**

```
collar ──BLE──▶ tools/bridge.py (Ubuntu host, bleak / BlueZ)
scale  ──BLE──▶     │ TCP 127.0.0.1:9000
                    ▼
              receiver container (Docker Engine)
```

The bridge is **never containerised**. Docker on Windows and Linux cannot see
the host Bluetooth adapter, so the bridge runs natively on the host and only
the receiver runs in Docker. The same bridge code works on both hosts; only
the Bluetooth backend changes.

## Ports

| Port | Process | Purpose |
|---|---|---|
| 9000/tcp | receiver (container) | raw telemetry frames from the bridge |
| 9100/tcp | bridge (host) | bridge status + command endpoint |
| 9101/tcp | receiver (container) | receiver status + command endpoint |

## Connection states

The bridge reports one of:

| State | Meaning |
|---|---|
| `starting` | bridge booting |
| `scanning` | looking for `ESP32-IMU` |
| `connecting` | BLE connection in progress |
| `connected` | notifications flowing |
| `stale` | connected but no frame for `--stale-seconds` (default 5 s) |
| `disconnected` | link lost, reconnect scheduled |

Reconnect policy:

- BLE: scan again after 1 s, then 2, 4, 8, 10 s (capped).
- TCP: reconnect to the receiver with the same 1→10 s backoff.
- On every successful BLE connection the bridge sends `TIME:<unix_ms>` so the
  collar's frames carry real timestamps.
- Frames that arrive while the receiver is down are dropped and counted, never
  buffered without bound.

## Two devices

| Device | BLE name | Frames |
|---|---|---|
| Collar | `ESP32-IMU` | `0x01` IMU, `0x02` temperature, `0x03` status |
| Weight station | `ESP32-SCALE` | `0x04` weight |

Start the bridge with `--scale` (or `-Scale` on PowerShell) to hold both BLE
links. Commands are routed by prefix:

| Command | Target |
|---|---|
| `PRED:`, `BEACON:`, `TIME:` | collar |
| `TARE`, `CAL:<grams>` | weight station |
| `SCALE:<cmd>` | weight station (prefix stripped) |
| `COLLAR:<cmd>` | collar (prefix stripped) |

Each link has its own state, counters, sequence gaps and `dev_eui`; `GET
:9100/status` returns the collar at the top level and both devices under
`links`.

## BLE details

- MTU requested by the collar: **247**. One 234-byte IMU frame fits in a single
  notification when the negotiated MTU is ≥ 237.
- If the MTU is smaller, the collar splits the frame with a one-byte envelope:
  `0x01` starts a frame, `0x02` continues it. The bridge reassembles before
  forwarding.
- Connection interval requested by the collar: **15–30 ms**, latency 0,
  supervision timeout 4 s.
- TX power: **+9 dBm** for venue range.
- 25 Hz sampling is batched into 17-row frames (680 ms), so the link is idle
  most of the time.

## Bridge status (`GET http://127.0.0.1:9100/status`)

```json
{
  "state": "connected",
  "device": "ESP32-IMU",
  "dev_eui": "3076f5fffef4187a",
  "address": "30:76:F5:F4:18:7A",
  "mtu": 247,
  "frames": 142,
  "bytes": 18640,
  "chunks": 142,
  "crc_errors": 0,
  "malformed": 0,
  "dropped": 0,
  "ble_reconnects": 1,
  "tcp_connected": true,
  "tcp_reconnects": 0,
  "last_frame_age_ms": 210,
  "rate_hz": 1.5,
  "gaps": {"imu": 0, "temperature": 0, "status": 0},
  "last_error": null
}
```

`POST /command` accepts either plain text or `{"command": "..."}`:

```
curl -X POST http://127.0.0.1:9100/command -d "BEACON:5"
curl -X POST http://127.0.0.1:9100/command -d "PRED:walking"
```

## Receiver status (`GET http://127.0.0.1:9101/status`)

Similar shape, with `client_connected`, per-type sequence gaps, CRC errors,
and frame rate. `POST /command` forwards a command to the bridge over the
existing TCP connection.

## Host prerequisites

**Windows**

- Bluetooth adapter enabled (WinRT).
- Python 3.12 and a virtual environment.
- Docker Desktop for the receiver.

**Ubuntu**

```bash
sudo apt install bluez
sudo systemctl enable --now bluetooth
sudo usermod -aG bluetooth "$USER"   # log out/in afterwards
python3 -m venv .venv
.venv/bin/pip install -r demo/tools/host-requirements.txt
```

`bleak` uses BlueZ on Linux; no root is needed when the user is in the
`bluetooth` group.

## Runbook

**Windows (development)**

```powershell
docker compose -f demo/docker-compose.yml up -d --build
.\demo\scripts\bridge.ps1 -Scale
curl http://127.0.0.1:9101/status
```

**Ubuntu (demo)**

```bash
docker compose -f demo/docker-compose.yml up -d --build
./demo/scripts/bridge.sh --scale
curl http://127.0.0.1:9101/status
```

The receiver accepts one bridge at a time. If the bridge restarts, the
receiver accepts the new connection and resets the per-connection counters.

## Fallbacks

- **USB serial:** `bridge.py --transport serial --serial-port COM5` (Windows)
  or `--serial-port /dev/ttyUSB0` (Ubuntu). The collar already emits the same
  frames on USB serial, and the bridge forwards them unchanged. Commands are
  written back to the serial port.
- **Replay:** `bridge.py --transport replay --replay-file capture.bin` feeds a
  capture through the same receive path without hardware, useful for UI and
  pipeline work.

## Acceptance criteria mapping

| AC | Evidence |
|---|---|
| Communication method confirmed | this document, BLE selected |
| Collar can establish a connection | BLE server in `demo/src/main.cpp`, bridge connect flow |
| Telemetry can be transmitted | bridge forwards frames to TCP |
| Multiple consecutive packets received | receiver counters and loopback test |
| Payload fields remain intact | CRC + `payload.decode_frame` before forwarding |
| Connection status can be determined | bridge `/status`, receiver `/status` |
| Loss/reconnection checked | backoff, re-advertising, reconnection test |

Activity classification remains pipeline-owned and is not part of this link.
