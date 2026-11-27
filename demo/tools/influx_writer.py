"""InfluxDB 2.x line-protocol writer for Human Demo telemetry (DATA-01).

Standard library only, so the ingest image stays dependency-free. Points are
buffered and posted to the InfluxDB write API in batches from a background
thread.
"""

from __future__ import annotations

import json
import math
import threading
import time
import urllib.parse
import urllib.request
from collections.abc import Callable
from typing import Any

from app.payload import Frame, ImuFrame, StatusFrame, TemperatureFrame, WeightFrame, dev_eui_from_mac

MEASUREMENT_IMU = "human_demo_imu"
MEASUREMENT_TEMPERATURE = "human_demo_temperature"
MEASUREMENT_STATUS = "human_demo_status"
MEASUREMENT_WEIGHT = "human_demo_weight"
MEASUREMENT_ACTIVITY = "human_demo_activity"


def _escape_tag(value: str) -> str:
    return (
        value.replace("\\", "\\\\")
        .replace(" ", "\\ ")
        .replace(",", "\\,")
        .replace("=", "\\=")
    )


def _field_value(value: Any) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return f"{value}i"
    if isinstance(value, float):
        if not math.isfinite(value):
            return "0"
        text = f"{value:.6f}".rstrip("0").rstrip(".")
        return text if text not in ("", "-") else "0"
    text = str(value).replace("\\", "\\\\").replace('"', '\\"')
    return f'"{text}"'


def _line(measurement: str, tags: dict[str, str], fields: dict[str, Any],
          timestamp_ms: int) -> str:
    tag_part = ",".join(f"{key}={_escape_tag(value)}" for key, value in tags.items())
    field_part = ",".join(f"{key}={_field_value(value)}" for key, value in fields.items())
    prefix = f"{measurement},{tag_part}" if tag_part else measurement
    return f"{prefix} {field_part} {int(timestamp_ms)}"


def _base_timestamp(frame: Frame) -> int:
    return frame.header.timestamp or int(time.time() * 1000)


def frame_to_lines(frame: Frame) -> list[str]:
    """Convert one decoded frame into Influx line-protocol points."""

    header = frame.header
    tags = {"device_id": header.device_id, "dev_eui": header.dev_eui}
    base = _base_timestamp(frame)
    common = {"sequence": header.sequence_number, "uptime_ms": header.uptime_ms}

    if isinstance(frame, ImuFrame):
        lines: list[str] = []
        count = len(frame.rows)
        for index, row in enumerate(frame.rows):
            timestamp = base - (count - 1 - index) * 40
            fields = {
                **common,
                "sample": index,
                "tick": frame.row_tick(index),
                "ax_g": row.ax_g,
                "ay_g": row.ay_g,
                "az_g": row.az_g,
                "gx_dps": row.gx_dps,
                "gy_dps": row.gy_dps,
                "gz_dps": row.gz_dps,
            }
            lines.append(_line(MEASUREMENT_IMU, tags, fields, timestamp))
        return lines

    if isinstance(frame, TemperatureFrame):
        temperature_c = frame.temperature_c
        fields = {
            **common,
            "ambient_c": frame.ambient_c,
            "object_c": frame.object_c,
            "temperature_c": temperature_c if temperature_c is not None else 0.0,
            "sensor": frame.sensor,
            "ambient_valid": frame.ambient_valid,
            "object_valid": frame.object_valid,
            "overflow": frame.overflow,
        }
        return [_line(MEASUREMENT_TEMPERATURE, tags, fields, base)]

    if isinstance(frame, StatusFrame):
        fields = {
            **common,
            "led_state": frame.led_state,
            "beacon_active": frame.beacon_active,
            "campaign_running": frame.campaign_running,
            "flashes_total": frame.flashes_total,
            "flashes_remaining": frame.flashes_remaining,
            "battery_mv": frame.battery_mv,
            "error_code": frame.error_code,
        }
        return [_line(MEASUREMENT_STATUS, tags, fields, base)]

    if isinstance(frame, WeightFrame):
        fields = {
            **common,
            "weight_g": frame.weight_g,
            "raw_counts": frame.raw_counts,
            "stable": frame.stable,
            "calibrated": frame.calibrated,
            "overload": frame.overload,
        }
        return [_line(MEASUREMENT_WEIGHT, tags, fields, base)]

    return []


def activity_to_lines(activity: dict, device_id: str | None = None,
                      timestamp_ms: int | None = None) -> list[str]:
    """Line protocol for an externally supplied activity result."""

    timestamp = timestamp_ms or int(time.time() * 1000)
    tags = {
        "label": str(activity.get("label", "unknown")),
        "source": str(activity.get("source", "external")),
    }
    if device_id:
        tags["device_id"] = device_id
        tags["dev_eui"] = dev_eui_from_mac(device_id)
    detail = {
        "probs": activity.get("probs") or {},
        "metrics": activity.get("metrics") or {},
    }
    fields = {
        "confidence": float(activity.get("confidence", 0.0)),
        "detail": json.dumps(detail, separators=(",", ":")),
    }
    return [_line(MEASUREMENT_ACTIVITY, tags, fields, timestamp)]


class InfluxWriter:
    def __init__(self, url: str, token: str, org: str, bucket: str,
                 flush_interval: float = 1.0, batch_size: int = 200,
                 sender: Callable[[str], None] | None = None,
                 start_thread: bool = True) -> None:
        self.url = url.rstrip("/")
        self.token = token
        self.org = org
        self.bucket = bucket
        self.flush_interval = flush_interval
        self.batch_size = batch_size
        self.enabled = bool(url and token and org and bucket)
        self._sender = sender or self._post
        self._buffer: list[str] = []
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._points = 0
        self._errors = 0
        self._last_error: str | None = None

        if self.enabled and start_thread:
            self._thread = threading.Thread(
                target=self._run, name="influx-flush", daemon=True
            )
            self._thread.start()

    def _post(self, payload: str) -> None:
        query = (
            f"{self.url}/api/v2/write?org={urllib.parse.quote(self.org)}"
            f"&bucket={urllib.parse.quote(self.bucket)}&precision=ms"
        )
        request = urllib.request.Request(
            query,
            data=payload.encode("utf-8"),
            headers={
                "Authorization": f"Token {self.token}",
                "Content-Type": "text/plain; charset=utf-8",
            },
            method="POST",
        )
        with urllib.request.urlopen(request, timeout=5) as response:
            response.read()

    def write_frame(self, frame: Frame) -> None:
        if not self.enabled:
            return
        self._enqueue(frame_to_lines(frame))

    def write_activity(self, activity: dict, device_id: str | None = None,
                       timestamp_ms: int | None = None) -> None:
        if not self.enabled:
            return
        self._enqueue(activity_to_lines(activity, device_id, timestamp_ms))

    def _enqueue(self, lines: list[str]) -> None:
        if not lines:
            return
        with self._lock:
            self._buffer.extend(lines)
            full = len(self._buffer) >= self.batch_size
        if full:
            self.flush()

    def flush(self) -> int:
        with self._lock:
            if not self._buffer:
                return 0
            payload = "\n".join(self._buffer) + "\n"
            count = len(self._buffer)
            self._buffer.clear()
        try:
            self._sender(payload)
        except Exception as exc:  # noqa: BLE001 - reported through status
            with self._lock:
                self._errors += 1
                self._last_error = str(exc)
            return 0
        with self._lock:
            self._points += count
            self._last_error = None
        return count

    def _run(self) -> None:
        while not self._stop.wait(self.flush_interval):
            self.flush()

    def close(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=2.0)
            self._thread = None
        self.flush()

    def status(self) -> dict:
        with self._lock:
            return {
                "enabled": self.enabled,
                "points": self._points,
                "buffered": len(self._buffer),
                "errors": self._errors,
                "last_error": self._last_error,
            }
