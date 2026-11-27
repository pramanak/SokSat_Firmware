"""Per-connection JSONL session log for Human Demo telemetry (DATA-01)."""

from __future__ import annotations

import json
import re
import threading
import time
from datetime import datetime, timezone
from pathlib import Path

from app.payload import Frame, frame_to_dict

_SAFE = re.compile(r"[^A-Za-z0-9_.-]+")


class SessionLogger:
    def __init__(self, directory: Path | None, peer: str | None) -> None:
        self.directory = Path(directory) if directory is not None else None
        self.peer = peer
        self.path: Path | None = None
        self._file = None
        self._lock = threading.Lock()

    @property
    def enabled(self) -> bool:
        return self.directory is not None

    def open(self) -> None:
        if self.directory is None:
            return
        self.directory.mkdir(parents=True, exist_ok=True)
        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S")
        suffix = f"{int(time.time() * 1000) % 1000:03d}"
        peer = _SAFE.sub("_", self.peer or "bridge").strip("_")[:40] or "bridge"
        self.path = self.directory / f"{stamp}-{suffix}-{peer}.jsonl"
        self._file = self.path.open("a", encoding="utf-8")

    def write(self, frame: Frame) -> None:
        if self._file is None:
            return
        record = {"received_at": time.time(), "frame": frame_to_dict(frame)}
        with self._lock:
            self._file.write(json.dumps(record, separators=(",", ":")) + "\n")
            self._file.flush()

    def write_activity(self, activity: dict, device_id: str | None = None) -> None:
        if self._file is None:
            return
        record = {
            "received_at": time.time(),
            "type": "activity",
            "device_id": device_id,
            "activity": activity,
        }
        with self._lock:
            self._file.write(json.dumps(record, separators=(",", ":")) + "\n")
            self._file.flush()

    def close(self) -> None:
        with self._lock:
            if self._file is not None:
                self._file.flush()
                self._file.close()
                self._file = None

    def status(self) -> dict:
        return {
            "enabled": self.enabled,
            "file": str(self.path) if self.path is not None else None,
        }
