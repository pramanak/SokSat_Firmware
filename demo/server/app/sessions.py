"""JSONL recording index for the Human Demo API (DATA-03 Part B)."""

from __future__ import annotations

import json
import re
import threading
from pathlib import Path
from typing import Any

_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]*\.jsonl$")
_MAX_LIMIT = 10000


class SessionNotFound(FileNotFoundError):
    """The requested recording does not exist."""


class SessionNameError(ValueError):
    """The requested recording name is not a safe ``.jsonl`` filename."""


class SessionStore:
    """List, inspect and read the JSONL sessions written by the pipeline."""

    def __init__(self, directory: Path | None) -> None:
        self.directory = Path(directory) if directory is not None else None
        self._cache: dict[str, tuple[int, int, dict[str, Any]]] = {}
        self._lock = threading.Lock()

    # -- path handling -------------------------------------------------
    def _resolve(self, name: str) -> Path:
        if not _NAME.match(name) or ".." in name:
            raise SessionNameError(f"invalid session name: {name!r}")
        if self.directory is None:
            raise SessionNotFound(name)
        root = self.directory.resolve()
        path = (root / name).resolve()
        if path.parent != root:
            raise SessionNameError(f"invalid session name: {name!r}")
        if not path.is_file():
            raise SessionNotFound(name)
        return path

    def _serialize(self, path: Path, active: Path | None) -> dict[str, Any]:
        stat = path.stat()
        key = (stat.st_mtime_ns, stat.st_size)
        with self._lock:
            cached = self._cache.get(path.name)
        if cached is not None and cached[0] == key[0] and cached[1] == key[1]:
            metadata = dict(cached[2])
        else:
            metadata = self._scan(path)
            metadata["bytes"] = stat.st_size
            metadata["modified_at"] = stat.st_mtime
            with self._lock:
                self._cache[path.name] = (key[0], key[1], dict(metadata))
        metadata["name"] = path.name
        metadata["active"] = active is not None and path.resolve() == active.resolve()
        return metadata

    @staticmethod
    def _scan(path: Path) -> dict[str, Any]:
        frames = 0
        activities = 0
        kinds: dict[str, int] = {}
        devices: dict[str, int] = {}
        started: float | None = None
        ended: float | None = None

        with path.open("r", encoding="utf-8") as handle:
            for line in handle:
                line = line.strip()
                if not line:
                    continue
                try:
                    record = json.loads(line)
                except ValueError:
                    continue
                received = record.get("received_at")
                if isinstance(received, (int, float)):
                    started = received if started is None else min(started, received)
                    ended = received if ended is None else max(ended, received)
                if record.get("type") == "activity":
                    activities += 1
                    device_id = record.get("device_id")
                    if device_id:
                        devices[str(device_id)] = devices.get(str(device_id), 0) + 1
                    continue
                frame = record.get("frame") or {}
                header = frame.get("header") or {}
                kind = header.get("type_name") or "unknown"
                kinds[kind] = kinds.get(kind, 0) + 1
                dev_eui = header.get("dev_eui")
                if dev_eui:
                    devices[str(dev_eui)] = devices.get(str(dev_eui), 0) + 1
                frames += 1

        return {
            "records": frames + activities,
            "frames": frames,
            "activities": activities,
            "kinds": kinds,
            "devices": devices,
            "started_at": started,
            "ended_at": ended,
            "duration_s": (
                round(ended - started, 3)
                if started is not None and ended is not None
                else None
            ),
        }

    # -- public API ----------------------------------------------------
    def list(self, active: Path | None = None) -> list[dict[str, Any]]:
        if self.directory is None or not self.directory.is_dir():
            return []
        sessions = []
        for path in self.directory.glob("*.jsonl"):
            try:
                sessions.append(self._serialize(path, active))
            except OSError:
                continue
        sessions.sort(key=lambda item: item.get("modified_at") or 0, reverse=True)
        return sessions

    def get(self, name: str, active: Path | None = None) -> dict[str, Any]:
        return self._serialize(self._resolve(name), active)

    def records(self, name: str, kind: str | None = None,
                offset: int = 0, limit: int = 1000) -> dict[str, Any]:
        path = self._resolve(name)
        offset = max(0, offset)
        limit = max(1, min(_MAX_LIMIT, limit))
        selected: list[dict] = []
        index = 0
        with path.open("r", encoding="utf-8") as handle:
            for line in handle:
                line = line.strip()
                if not line:
                    continue
                try:
                    record = json.loads(line)
                except ValueError:
                    continue
                record_kind = (
                    "activity"
                    if record.get("type") == "activity"
                    else ((record.get("frame") or {}).get("header") or {}).get(
                        "type_name", "unknown"
                    )
                )
                if kind and record_kind != kind:
                    continue
                if index < offset:
                    index += 1
                    continue
                if len(selected) >= limit:
                    break
                selected.append(record)
                index += 1
        return {
            "name": name,
            "kind": kind,
            "offset": offset,
            "limit": limit,
            "records": selected,
        }

    def download(self, name: str) -> Path:
        return self._resolve(name)
