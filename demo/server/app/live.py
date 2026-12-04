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
from typing import Any, Iterable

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

DEFAULT_ACTIVITY_CLASSES = ("standing", "walking", "running")


def _env_int(name: str, default: int) -> int:
    raw = os.environ.get(name, "").strip()
    if not raw:
        return default
    try:
        return int(raw)
    except ValueError:
        log.warning("invalid %s=%r, using %d", name, raw, default)
        return default


def _env_float(name: str, default: float) -> float:
    raw = os.environ.get(name, "").strip()
    if not raw:
        return default
    try:
        return float(raw)
    except ValueError:
        log.warning("invalid %s=%r, using %s", name, raw, default)
        return default


@dataclass
class Subscriber:
    queue: asyncio.Queue
    kinds: set[str] | None = None
    dropped: int = 0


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
    stale_after_s: float = 10.0
    history_events: int = 1000
    activity_classes: tuple[str, ...] = DEFAULT_ACTIVITY_CLASSES

    @classmethod
    def from_env(cls) -> "Settings":
        sessions = os.environ.get("HUMAN_DEMO_SESSIONS_DIR", "").strip()
        classes = os.environ.get("HUMAN_DEMO_ACTIVITY_CLASSES", "").strip()
        return cls(
            tcp_host=os.environ.get("HUMAN_DEMO_TCP_HOST", "0.0.0.0").strip(),
            tcp_port=_env_int("HUMAN_DEMO_TCP_PORT", 9000),
            sessions_dir=Path(sessions) if sessions else None,
            influx_url=os.environ.get("INFLUX_URL", "").strip(),
            influx_token=os.environ.get("INFLUX_TOKEN", "").strip(),
            influx_org=os.environ.get("INFLUX_ORG", "human-demo").strip(),
            influx_bucket=os.environ.get("INFLUX_BUCKET", "human-demo").strip(),
            cors_origins=os.environ.get("HUMAN_DEMO_CORS_ORIGINS", "*").strip(),
            weight_window_s=_env_float("HUMAN_DEMO_WEIGHT_WINDOW_S", 5.0),
            devices_path=(
                Path(os.environ["HUMAN_DEMO_DEVICES"])
                if os.environ.get("HUMAN_DEMO_DEVICES", "").strip()
                else None
            ),
            stale_after_s=_env_float("HUMAN_DEMO_STALE_AFTER_S", 10.0),
            history_events=max(1, _env_int("HUMAN_DEMO_HISTORY_EVENTS", 1000)),
            activity_classes=(
                tuple(item.strip() for item in classes.split(",") if item.strip())
                if classes
                else DEFAULT_ACTIVITY_CLASSES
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
        self.reboots: dict[str, int] = {}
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
        self._loop: asyncio.AbstractEventLoop | None = None
        self._event_id = 0
        self._history: deque[dict] = deque(maxlen=self.settings.history_events)
        self._subscribers: dict[int, Subscriber] = {}
        self._next_subscriber = 0
        self._ws_dropped = 0
        self.bridge_connections = 0
        self.takeovers = 0
        self.stream_mono: dict[str, float] = {}
        self.stream_time: dict[str, float] = {}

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
        self._loop = asyncio.get_running_loop()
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
        with self._lock:
            self._subscribers.clear()
        self._loop = None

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
            self.bridge_connections += 1
            if previous is not None:
                self.takeovers += 1
        log.info("bridge connected from %s", self.peer)
        if previous is not None:
            log.info("new bridge connection replaced the previous one")
        self._broadcast_event(
            "link",
            {"state": "connected", "peer": self.peer, "device_id": self.device_id},
        )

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
                for raw, frame in self._feed(parser, data):
                    self._handle_frame(raw, frame)
        except asyncio.CancelledError:
            raise
        except Exception as exc:  # noqa: BLE001
            log.warning("bridge client error: %s", exc)
        finally:
            session.close()
            is_current = self.writer is writer
            if self.session is session:
                self.session = None
            if is_current:
                self.writer = None
            peer = self.peer
            with self._lock:
                if is_current:
                    self.state = "disconnected"
                    self.peer = None
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
            if is_current:
                self._broadcast_event(
                    "link", {"state": "disconnected", "peer": peer,
                             "device_id": self.device_id}
                )
            log.info("bridge disconnected")

    def _feed(self, parser: FrameStream, data: bytes) -> list[tuple[bytes, Frame]]:
        """Feed bytes and accumulate parser error counters across clients."""

        before_crc = parser.crc_errors
        before_malformed = parser.malformed
        frames = parser.feed_raw(data)
        with self._lock:
            self.crc_errors += parser.crc_errors - before_crc
            self.malformed += parser.malformed - before_malformed
        return frames

    def feed_bytes(self, data: bytes) -> None:
        """Feed raw frame bytes directly (tests, replay tooling)."""

        for raw, frame in self._feed(self.parser, data):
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
                if (
                    header.sequence_number < previous
                    and previous - header.sequence_number < 0x8000
                ):
                    # The collar restarted, so its 16-bit counter restarted too.
                    self.reboots[kind] = self.reboots.get(kind, 0) + 1
                else:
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
            self.stream_mono[kind] = now
            self.stream_time[kind] = time.time()
            self._recent.append(now)
            while self._recent and now - self._recent[0] > 2.0:
                self._recent.popleft()

        if self.influx is not None:
            self.influx.write_frame(frame)
        if self.session is not None:
            self.session.write(frame)

        self._broadcast_event(
            "frame",
            {
                "kind": kind,
                "device_id": header.device_id,
                "dev_eui": header.dev_eui,
                "received_at": self.stream_time[kind],
                "frame": latest,
            },
        )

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
        self._broadcast_event("activity", {"activity": dict(activity)})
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

    def _devices_snapshot(self) -> dict:
        devices = {}
        for dev_eui, info in self.devices.items():
            entry = {
                "device_id": info["device_id"],
                "counts": dict(info["counts"]),
                "latest": {kind: latest for kind, latest in info["latest"].items()},
            }
            entry.update(self.registry.get(dev_eui, {}))
            devices[dev_eui] = entry
        return devices

    def _age_seconds(self) -> float | None:
        if self.last_frame_mono is None:
            return None
        return round(time.monotonic() - self.last_frame_mono, 3)

    def _freshness(self) -> dict:
        age = self._age_seconds()
        streams = {
            kind: round(time.monotonic() - mono, 3)
            for kind, mono in self.stream_mono.items()
        }
        return {
            "last_frame_age_s": age,
            "stale": age is None or age > self.settings.stale_after_s,
            "stale_after_s": self.settings.stale_after_s,
            "streams": streams,
        }

    def _link_snapshot(self) -> dict:
        age = self._age_seconds()
        return {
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
            "reboots": dict(self.reboots),
            "last_frame_age_ms": None if age is None else int(age * 1000),
            "stale": age is None or age > self.settings.stale_after_s,
            "rate_hz": round(len(self._recent) / 2.0, 2),
            "bridge_connections": self.bridge_connections,
            "takeovers": self.takeovers,
        }

    def _activity_snapshot(self) -> dict:
        activity = dict(self.activity)
        incoming = dict(activity.get("probs") or {})
        classes = list(self.settings.activity_classes)
        probs = {name: float(incoming.get(name, 0.0)) for name in classes}
        for name, value in incoming.items():
            if name not in probs:
                probs[name] = value
        activity["classes"] = classes
        activity["probs"] = probs
        return activity

    def _telemetry_live(self) -> dict:
        temperature = self.latest.get("temperature") or {}
        imu = self.latest.get("imu") or {}
        weight = self.latest.get("weight") or {}
        status_frame = self.latest.get("status") or {}
        rows = imu.get("rows") or []
        last = rows[-1] if rows else {}
        pairing = self._weight_pairing()
        error_code = status_frame.get("error_code")
        imu_ok = None if error_code is None else not bool(error_code & 0x01)
        temperature_valid = temperature.get("temperature_c") is not None
        return {
            "temperature": {
                "c": temperature.get("temperature_c"),
                "sensor": temperature.get("sensor", "none"),
                "valid": temperature_valid,
                "updated_at": self.stream_time.get("temperature"),
            },
            "motion": {
                "ax_ms2": last.get("ax_ms2"),
                "ay_ms2": last.get("ay_ms2"),
                "az_ms2": last.get("az_ms2"),
                "gx_dps": last.get("gx_dps"),
                "gy_dps": last.get("gy_dps"),
                "gz_dps": last.get("gz_dps"),
                "row_tick_ms": imu.get("tick_ms"),
                "rows": imu.get("row_count", 0),
                "updated_at": self.stream_time.get("imu"),
            },
            "weight": {
                "weight_kg": weight.get("weight_kg"),
                "weight_g": weight.get("weight_g"),
                "stable": weight.get("stable"),
                "calibrated": weight.get("calibrated"),
                "paired": pairing.get("paired"),
                "updated_at": self.stream_time.get("weight"),
            },
            "battery": {
                "mv": status_frame.get("battery_mv"),
                "valid": status_frame.get("battery_valid"),
            },
            "sensors": {
                "imu": imu_ok,
                "ntc": temperature_valid if temperature else None,
            },
            "weight_pairing": pairing,
        }

    def live(self) -> dict:
        """Flat, UI-ready snapshot used by ``GET /api/live`` and the WS hello."""

        with self._lock:
            payload = {
                "v": 1,
                "service": "human-demo-api",
                "contract": "1.0",
                "server_time": time.time(),
                "connected": self.state == "connected",
                "link": self._link_snapshot(),
                "freshness": self._freshness(),
                "activity": self._activity_snapshot(),
                **self._telemetry_live(),
                "devices": self._devices_snapshot(),
                "history": {"count": len(self._history), "last_id": self._event_id},
                "ws": {"clients": len(self._subscribers), "dropped": self._ws_dropped},
            }
        return payload

    def status(self) -> dict:
        with self._lock:
            link = self._link_snapshot()
            freshness = self._freshness()
            telemetry = dict(self.latest)
            pairing = self._weight_pairing()
            devices = self._devices_snapshot()
            activity = self._activity_snapshot()
            session_file = self.session.path if self.session is not None else None
            ws = {
                "clients": len(self._subscribers),
                "dropped": self._ws_dropped,
            }
            history = {"count": len(self._history), "last_id": self._event_id}

        return {
            "service": "human-demo-api",
            "contract": "1.0",
            "link": link,
            "freshness": freshness,
            "devices": devices,
            "telemetry": telemetry,
            "weight_pairing": pairing,
            "activity": activity,
            "ws": ws,
            "history": history,
            "storage": {
                "influx": self.influx.status() if self.influx is not None else {"enabled": False},
                "session_file": str(session_file) if session_file else None,
            },
        }

    # -- live event bus ------------------------------------------------
    def _broadcast_event(self, event_type: str, payload: dict) -> None:
        loop = self._loop
        if loop is None or loop.is_closed():
            return

        def deliver() -> None:
            with self._lock:
                self._event_id += 1
                event = {
                    "v": 1,
                    "id": self._event_id,
                    "type": event_type,
                    "ts": time.time(),
                }
                event.update(payload)
                self._history.append(event)
                subscribers = list(self._subscribers.values())
            for sub in subscribers:
                if (
                    sub.kinds is not None
                    and event_type == "frame"
                    and event.get("kind") not in sub.kinds
                ):
                    continue
                self._enqueue(sub, event)

        try:
            running = asyncio.get_running_loop()
        except RuntimeError:
            running = None
        if running is loop:
            deliver()
        else:
            loop.call_soon_threadsafe(deliver)

    def _enqueue(self, sub: Subscriber, event: dict) -> None:
        try:
            sub.queue.put_nowait(event)
            return
        except asyncio.QueueFull:
            pass
        try:
            sub.queue.get_nowait()
        except asyncio.QueueEmpty:
            pass
        sub.dropped += 1
        with self._lock:
            self._ws_dropped += 1
        try:
            sub.queue.put_nowait(
                {"v": 1, "type": "drop", "ts": time.time(), "dropped": sub.dropped}
            )
        except asyncio.QueueFull:
            pass
        try:
            sub.queue.put_nowait(event)
        except asyncio.QueueFull:
            pass

    def subscribe(self, kinds: Iterable[str] | None = None, since: int | None = None,
                  replay: int | None = None) -> tuple[int, Subscriber, list[dict]]:
        with self._lock:
            self._next_subscriber += 1
            sub_id = self._next_subscriber
            sub = Subscriber(
                asyncio.Queue(maxsize=256),
                kinds=set(kinds) if kinds else None,
            )
            self._subscribers[sub_id] = sub
            history = list(self._history)

        backfill: list[dict] = []
        if since is not None or replay is not None:
            if replay is not None:
                replay = max(0, replay)
            selected: list[dict] = []
            for event in history:
                if since is not None and event["id"] <= since:
                    continue
                if (
                    sub.kinds is not None
                    and event["type"] == "frame"
                    and event.get("kind") not in sub.kinds
                ):
                    continue
                selected.append(event)
            if replay is not None and replay > 0:
                selected = selected[-replay:]
            backfill = selected
        return sub_id, sub, backfill

    def unsubscribe(self, sub_id: int) -> None:
        with self._lock:
            self._subscribers.pop(sub_id, None)

    def update_subscription(self, sub_id: int, kinds: Iterable[str] | None) -> None:
        with self._lock:
            sub = self._subscribers.get(sub_id)
            if sub is not None:
                sub.kinds = set(kinds) if kinds else None

    def ws_status(self) -> dict:
        with self._lock:
            return {
                "clients": len(self._subscribers),
                "dropped": self._ws_dropped,
                "history": len(self._history),
                "last_id": self._event_id,
            }
