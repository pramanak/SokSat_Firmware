"""Live Human Demo pipeline: TCP frame ingestion, state and storage.

DATA-03 Part A. The UI contract is still pending, so this service exposes the
internal status/activity/command endpoints only; no WebSocket yet. Activity
results are produced externally and posted by the teammate's pipeline/UI.
"""

from __future__ import annotations

import asyncio
import json
import logging
import os
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path
from typing import Any

TOOLS = Path(__file__).resolve().parents[2] / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

from app.payload import Frame, FrameStream, ImuFrame, PayloadError, StatusFrame, TemperatureFrame  # noqa: E402
from influx_writer import InfluxWriter  # noqa: E402
from session_log import SessionLogger  # noqa: E402

log = logging.getLogger("pipeline")

ACTIVITY_LABELS = (
    "unknown",
    "still",
    "walking",
    "running",
    "sitting",
    "standing",
    "uncertain",
)


@dataclass
class Settings:
    tcp_host: str = "0.0.0.0"
    tcp_port: int = 9000
    sessions_dir: Path | None = None
    influx_url: str = ""
    influx_token: str = ""
    influx_org: str = "human-demo"
    influx_bucket: str = "human-demo"
    cors_origins: str = "*"
    weight_window_s: float = 5.0
    devices_path: Path | None = None

    @classmethod
    def from_env(cls) -> "Settings":
        sessions = os.environ.get("HUMAN_DEMO_SESSIONS_DIR", "").strip()
        return cls(
            tcp_host=os.environ.get("HUMAN_DEMO_TCP_HOST", "0.0.0.0").strip(),
            tcp_port=int(os.environ.get("HUMAN_DEMO_TCP_PORT", "9000")),
            sessions_dir=Path(sessions) if sessions else None,
            influx_url=os.environ.get("INFLUX_URL", "").strip(),
            influx_token=os.environ.get("INFLUX_TOKEN", "").strip(),
            influx_org=os.environ.get("INFLUX_ORG", "human-demo").strip(),
            influx_bucket=os.environ.get("INFLUX_BUCKET", "human-demo").strip(),
            cors_origins=os.environ.get("HUMAN_DEMO_CORS_ORIGINS", "*").strip(),
            weight_window_s=float(os.environ.get("HUMAN_DEMO_WEIGHT_WINDOW_S", "5")),
            devices_path=(
                Path(os.environ["HUMAN_DEMO_DEVICES"])
                if os.environ.get("HUMAN_DEMO_DEVICES", "").strip()
                else None
            ),
        )


class LivePipeline:
    def __init__(self, settings: Settings | None = None,
                 influx: InfluxWriter | None = None) -> None:
        self.settings = settings or Settings.from_env()
        self.influx = influx
        if self.influx is None and self.settings.influx_url and self.settings.influx_token:
            self.influx = InfluxWriter(
                self.settings.influx_url,
                self.settings.influx_token,
                self.settings.influx_org,
                self.settings.influx_bucket,
            )
        self.sessions_dir = self.settings.sessions_dir
        self.server: asyncio.AbstractServer | None = None
        self.tcp_port = self.settings.tcp_port
        self.writer: asyncio.StreamWriter | None = None
        self.session: SessionLogger | None = None
        self.state = "disconnected"
        self.peer: str | None = None
        self.device_id: str | None = None
        self.dev_eui: str | None = None
        self.frames = 0
        self.bytes = 0
        self.crc_errors = 0
        self.malformed = 0
        self.counts: dict[str, int] = {}
        self.seq: dict[str, int] = {}
        self.gaps: dict[str, int] = {}
        self.last_frame_mono: float | None = None
        self.latest: dict[str, dict | None] = {
            "imu": None,
            "temperature": None,
            "status": None,
            "weight": None,
        }
        self.devices: dict[str, dict[str, Any]] = {}
        self.registry = self._load_registry(self.settings.devices_path)
        self.activity: dict[str, Any] = {
            "label": "unknown",
            "confidence": 0.0,
            "probs": {},
            "metrics": {},
            "source": "external",
            "updated_at": None,
        }
        self.parser = FrameStream()
        self._recent: deque[float] = deque(maxlen=256)
        self._lock = threading.Lock()

    @staticmethod
    def _load_registry(path: Path | None) -> dict[str, dict]:
        """Load optional role/label metadata keyed by DevEUI."""

        if path is None:
            return {}
        try:
            data = json.loads(Path(path).read_text(encoding="utf-8"))
        except (OSError, ValueError, TypeError) as exc:
            log.warning("device registry not loaded (%s): %s", path, exc)
            return {}
        registry: dict[str, dict] = {}
        for item in data.get("devices", []):
            eui = (
                str(item.get("dev_eui", ""))
                .replace(":", "")
                .replace("-", "")
                .lower()
            )
            if len(eui) != 16:
                continue
            registry[eui] = {
                key: item[key] for key in ("role", "label") if key in item
            }
        return registry

    def _default_device_id(self) -> str | None:
        for info in self.devices.values():
            if any(kind in info["latest"] for kind in ("imu", "temperature", "status")):
                return info["device_id"]
        return self.device_id

    # -- lifecycle -----------------------------------------------------
    async def start(self) -> None:
        self.server = await asyncio.start_server(
            self._handle_client, self.settings.tcp_host, self.settings.tcp_port
        )
        sockets = self.server.sockets or []
        if sockets:
            self.tcp_port = sockets[0].getsockname()[1]
        log.info("Human Demo pipeline listening for the bridge on %s:%d",
                 self.settings.tcp_host, self.tcp_port)

    async def stop(self) -> None:
        if self.server is not None:
            self.server.close()
            try:
                await self.server.wait_closed()
            except Exception:
                pass
            self.server = None
        writer = self.writer
        self.writer = None
        if writer is not None:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
        if self.session is not None:
            self.session.close()
            self.session = None
        if self.influx is not None:
            self.influx.close()

    # -- bridge side ---------------------------------------------------
    async def _handle_client(self, reader: asyncio.StreamReader,
                             writer: asyncio.StreamWriter) -> None:
        previous = self.writer
        if previous is not None:
            previous.close()
        self.writer = writer
        self.peer = str(writer.get_extra_info("peername"))
        with self._lock:
            self.state = "connected"
        log.info("bridge connected from %s", self.peer)

        session = SessionLogger(self.sessions_dir, self.peer)
        session.open()
        self.session = session
        if session.path is not None:
            log.info("session log: %s", session.path)

        parser = FrameStream()
        try:
            while True:
                data = await reader.read(4096)
                if not data:
                    break
                for raw, frame in parser.feed_raw(data):
                    self._handle_frame(raw, frame)
        except asyncio.CancelledError:
            raise
        except Exception as exc:  # noqa: BLE001
            log.warning("bridge client error: %s", exc)
        finally:
            session.close()
            if self.session is session:
                self.session = None
            if self.writer is writer:
                self.writer = None
            with self._lock:
                self.state = "disconnected"
                self.peer = None
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
            log.info("bridge disconnected")

    def feed_bytes(self, data: bytes) -> None:
        """Feed raw frame bytes directly (tests, replay tooling)."""

        for raw, frame in self.parser.feed_raw(data):
            self._handle_frame(raw, frame)

    def _handle_frame(self, raw: bytes, frame: Frame) -> None:
        header = frame.header
        kind = header.type_name
        now = time.monotonic()
        with self._lock:
            self.frames += 1
            self.bytes += len(raw)
            self.device_id = header.device_id
            self.dev_eui = header.dev_eui
            previous = self.seq.get(kind)
            if previous is not None:
                gap = (header.sequence_number - previous - 1) % 0x10000
                self.gaps[kind] = self.gaps.get(kind, 0) + gap
            self.seq[kind] = header.sequence_number
            self.counts[kind] = self.counts.get(kind, 0) + 1
            latest = frame.as_dict()
            self.latest[kind] = latest
            device = self.devices.setdefault(
                header.dev_eui,
                {"device_id": header.device_id, "counts": {}, "latest": {}},
            )
            device["counts"][kind] = device["counts"].get(kind, 0) + 1
            device["latest"][kind] = latest
            self.last_frame_mono = now
            self._recent.append(now)
            while self._recent and now - self._recent[0] > 2.0:
                self._recent.popleft()

        if self.influx is not None:
            self.influx.write_frame(frame)
        if self.session is not None:
            self.session.write(frame)

    # -- external activity ---------------------------------------------
    def set_activity(self, label: str, confidence: float,
                     probs: dict[str, float] | None = None,
                     metrics: dict[str, Any] | None = None,
                     source: str = "external",
                     device_id: str | None = None) -> dict:
        label = (label or "").strip()
        if not label:
            raise ValueError("activity label is required")
        if not 0.0 <= float(confidence) <= 1.0:
            raise ValueError("activity confidence must be between 0 and 1")
        if device_id is None:
            with self._lock:
                device_id = self._default_device_id()
        device = device_id
        activity = {
            "label": label,
            "confidence": float(confidence),
            "probs": dict(probs or {}),
            "metrics": dict(metrics or {}),
            "source": source or "external",
            "device_id": device,
            "updated_at": time.time(),
        }
        with self._lock:
            self.activity = activity
        if self.influx is not None:
            self.influx.write_activity(activity, device_id=device)
        if self.session is not None:
            self.session.write_activity(activity, device_id=device)
        return dict(activity)

    # -- commands ------------------------------------------------------
    async def send_command(self, command: str) -> None:
        writer = self.writer
        if writer is None:
            raise RuntimeError("bridge is not connected")
        writer.write((command.strip() + "\n").encode())
        await writer.drain()

    # -- status --------------------------------------------------------
    def _weight_pairing(self) -> dict:
        """Pair the latest weight with the latest collar frame by timestamp."""

        window = float(self.settings.weight_window_s)
        weight = self.latest.get("weight")
        collar = self.latest.get("temperature") or self.latest.get("imu")
        if weight is None:
            return {"paired": False, "reason": "no_weight", "window_s": window}
        if collar is None:
            return {"paired": False, "reason": "no_collar", "window_s": window}
        weight_ts = weight["header"]["timestamp"]
        collar_ts = collar["header"]["timestamp"]
        if not weight_ts or not collar_ts:
            return {"paired": False, "reason": "time_not_synced", "window_s": window}
        delta_s = (weight_ts - collar_ts) / 1000.0
        return {
            "paired": abs(delta_s) <= window,
            "delta_s": round(delta_s, 3),
            "window_s": window,
            "weight_ts": weight_ts,
            "collar_ts": collar_ts,
        }

    def status(self) -> dict:
        with self._lock:
            age = (
                None
                if self.last_frame_mono is None
                else int((time.monotonic() - self.last_frame_mono) * 1000)
            )
            link = {
                "state": self.state,
                "peer": self.peer,
                "device_id": self.device_id,
                "dev_eui": self.dev_eui,
                "frames": self.frames,
                "bytes": self.bytes,
                "crc_errors": self.crc_errors,
                "malformed": self.malformed,
                "counts": dict(self.counts),
                "seq": dict(self.seq),
                "gaps": dict(self.gaps),
                "last_frame_age_ms": age,
                "rate_hz": round(len(self._recent) / 2.0, 2),
            }
            telemetry = dict(self.latest)
            pairing = self._weight_pairing()
            devices = {}
            for dev_eui, info in self.devices.items():
                entry = {
                    "device_id": info["device_id"],
                    "counts": dict(info["counts"]),
                    "latest": {
                        kind: latest for kind, latest in info["latest"].items()
                    },
                }
                entry.update(self.registry.get(dev_eui, {}))
                devices[dev_eui] = entry
            activity = dict(self.activity)
            session_file = self.session.path if self.session is not None else None

        return {
            "service": "human-demo-api",
            "contract": "draft; UI schema pending",
            "link": link,
            "devices": devices,
            "telemetry": telemetry,
            "weight_pairing": pairing,
            "activity": activity,
            "storage": {
                "influx": self.influx.status() if self.influx is not None else {"enabled": False},
                "session_file": str(session_file) if session_file else None,
            },
        }
