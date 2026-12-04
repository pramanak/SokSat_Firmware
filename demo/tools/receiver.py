#!/usr/bin/env python3
"""Reference TCP receiver for the Human Demo collar (COM-02).

The bridge forwards raw COM-01 frames here. This script decodes them, keeps
per-type sequence statistics and exposes a small status/command endpoint so
the link can be checked without the full pipeline.

Runs in Docker on the VM or natively for bench checks.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import logging
import os
import signal
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]  # demo/
sys.path.insert(0, str(ROOT / "server"))

from app.payload import (  # noqa: E402
    FrameStream,
    ImuFrame,
    StatusFrame,
    TemperatureFrame,
    WeightFrame,
    frame_to_dict,
)
from influx_writer import InfluxWriter  # noqa: E402
from session_log import SessionLogger  # noqa: E402

log = logging.getLogger("receiver")


@dataclass
class Stats:
    clients: int = 0
    peer: str | None = None
    frames: int = 0
    bytes: int = 0
    crc_errors: int = 0
    malformed: int = 0
    commands: int = 0
    last_frame_mono: float | None = None
    seq: dict[str, int] = field(default_factory=dict)
    gaps: dict[str, int] = field(default_factory=dict)
    reboots: dict[str, int] = field(default_factory=dict)
    dev_eui: str | None = None
    counts: dict[str, int] = field(default_factory=dict)
    last: dict[str, dict] = field(default_factory=dict)
    _recent: deque[float] = field(default_factory=lambda: deque(maxlen=256), repr=False)
    _lock: threading.Lock = field(default_factory=threading.Lock, repr=False)

    def note_frame(self, frame, size: int) -> None:
        header = frame.header
        kind = header.type_name
        now = time.monotonic()
        with self._lock:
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
            self.frames += 1
            self.bytes += size
            self.last_frame_mono = now
            self._recent.append(now)
            while self._recent and now - self._recent[0] > 2.0:
                self._recent.popleft()

            if isinstance(frame, ImuFrame):
                self.last["imu"] = {
                    "seq": header.sequence_number,
                    "rows": len(frame.rows),
                    "tick": frame.tick,
                    "timestamp": header.timestamp,
                    "az_g": round(frame.rows[0].az_g, 6) if frame.rows else None,
                }
            elif isinstance(frame, TemperatureFrame):
                self.last["temperature"] = {
                    "seq": header.sequence_number,
                    "ambient_c": frame.ambient_c,
                    "object_c": frame.object_c,
                    "valid": frame.ambient_valid and frame.object_valid,
                }
            elif isinstance(frame, StatusFrame):
                self.last["status"] = {
                    "seq": header.sequence_number,
                    "led_state": frame.led_state,
                    "beacon_active": frame.beacon_active,
                    "battery_mv": frame.battery_mv,
                }
            elif isinstance(frame, WeightFrame):
                self.last["weight"] = {
                    "seq": header.sequence_number,
                    "weight_g": frame.weight_g,
                    "stable": frame.stable,
                    "calibrated": frame.calibrated,
                }

    def note_error(self, kind: str, message: str) -> None:
        with self._lock:
            if kind == "crc":
                self.crc_errors += 1
            else:
                self.malformed += 1
            log.warning("frame rejected (%s): %s", kind, message)

    def snapshot(self) -> dict:
        with self._lock:
            age = (
                None
                if self.last_frame_mono is None
                else int((time.monotonic() - self.last_frame_mono) * 1000)
            )
            return {
                "client_connected": self.clients > 0,
                "peer": self.peer,
                "dev_eui": self.dev_eui,
                "frames": self.frames,
                "bytes": self.bytes,
                "counts": dict(self.counts),
                "crc_errors": self.crc_errors,
                "malformed": self.malformed,
                "commands": self.commands,
                "last_frame_age_ms": age,
                "rate_hz": round(len(self._recent) / 2.0, 2),
                "seq": dict(self.seq),
                "gaps": dict(self.gaps),
                "reboots": dict(self.reboots),
            }


class _StatusHandler(BaseHTTPRequestHandler):
    receiver: "TelemetryReceiver"

    def do_GET(self) -> None:  # noqa: N802 - http.server API
        if self.path != "/status":
            self.send_error(404)
            return
        self._respond(200, self.receiver.status())

    def do_POST(self) -> None:  # noqa: N802
        if self.path != "/command":
            self.send_error(404)
            return
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length).decode("utf-8", errors="replace").strip()
        command = raw
        if raw.startswith("{"):
            try:
                command = str(json.loads(raw).get("command", "")).strip()
            except json.JSONDecodeError:
                command = ""
        if not command:
            self._respond(400, {"error": "missing command"})
            return
        self.receiver.queue_command(command)
        self._respond(200, {"queued": command})

    def _respond(self, status: int, payload: dict) -> None:
        body = json.dumps(payload).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_args) -> None:
        return


class TelemetryReceiver:
    def __init__(self, host: str = "0.0.0.0", port: int = 9000,
                 status_host: str = "127.0.0.1", status_port: int | None = 9101,
                 time_sync: bool = True, quiet: bool = False,
                 full: bool = False, influx: InfluxWriter | None = None,
                 sessions_dir: Path | None = None) -> None:
        self.host = host
        self.port = port
        self.status_host = status_host
        self.status_port = status_port
        self.time_sync = time_sync
        self.quiet = quiet
        self.full = full
        self.influx = influx
        self.sessions_dir = Path(sessions_dir) if sessions_dir is not None else None
        self.session: SessionLogger | None = None
        self.stats = Stats()
        self.stop_event = asyncio.Event()
        self.loop: asyncio.AbstractEventLoop | None = None
        self.server: asyncio.AbstractServer | None = None
        self.writer: asyncio.StreamWriter | None = None
        self._http_server: ThreadingHTTPServer | None = None

    async def start(self) -> None:
        self.loop = asyncio.get_running_loop()
        self.server = await asyncio.start_server(self._handle_client, self.host, self.port)
        sockets = self.server.sockets or []
        if sockets:
            self.port = sockets[0].getsockname()[1]
        if self.status_port is not None:
            self._start_status_server()
        log.info("receiver listening on %s:%d", self.host, self.port)

    async def run(self) -> None:
        await self.start()
        try:
            await self.stop_event.wait()
        finally:
            await self.stop()

    async def stop(self) -> None:
        self.stop_event.set()
        if self.server is not None:
            self.server.close()
            try:
                await self.server.wait_closed()
            except Exception:
                pass
            self.server = None
        if self.writer is not None:
            self.writer.close()
            try:
                await self.writer.wait_closed()
            except Exception:
                pass
            self.writer = None
        if self._http_server is not None:
            self._http_server.shutdown()
            self._http_server.server_close()
            self._http_server = None
        if self.influx is not None:
            self.influx.close()
            self.influx = None

    def status(self) -> dict:
        snapshot = self.stats.snapshot()
        snapshot["influx"] = (
            self.influx.status() if self.influx is not None else {"enabled": False}
        )
        snapshot["session_file"] = (
            self.session.status()["file"] if self.session is not None else None
        )
        return snapshot

    def queue_command(self, command: str) -> None:
        if self.loop is None:
            return
        command = command.strip()
        if command:
            self.loop.call_soon_threadsafe(
                lambda: asyncio.create_task(self._send_safe(command))
            )

    async def _send_safe(self, command: str) -> None:
        try:
            await self.send_command(command)
        except Exception as exc:  # noqa: BLE001
            log.warning("command %r failed: %s", command, exc)

    async def send_command(self, command: str) -> None:
        writer = self.writer
        if writer is None:
            raise RuntimeError("no bridge connected")
        writer.write((command + "\n").encode())
        await writer.drain()
        with self.stats._lock:
            self.stats.commands += 1
        log.info("command sent: %s", command)

    def _start_status_server(self) -> None:
        handler = type("BoundReceiverHandler", (_StatusHandler,), {"receiver": self})
        server = ThreadingHTTPServer((self.status_host, self.status_port), handler)
        self.status_port = server.server_address[1]
        thread = threading.Thread(
            target=server.serve_forever, name="receiver-status", daemon=True
        )
        thread.start()
        self._http_server = server
        log.info("receiver status on http://%s:%d/status", self.status_host, self.status_port)

    async def _handle_client(self, reader: asyncio.StreamReader,
                             writer: asyncio.StreamWriter) -> None:
        peer = writer.get_extra_info("peername")
        previous = self.writer
        if previous is not None:
            previous.close()
        self.writer = writer
        with self.stats._lock:
            self.stats.clients = 1
            self.stats.peer = str(peer)
        log.info("bridge connected from %s", peer)

        session = SessionLogger(self.sessions_dir, str(peer))
        session.open()
        self.session = session
        if session.path is not None:
            log.info("session log: %s", session.path)

        if self.time_sync:
            try:
                await self.send_command(f"TIME:{int(time.time() * 1000)}")
            except Exception as exc:  # noqa: BLE001
                log.warning("initial time sync failed: %s", exc)

        parser = FrameStream()
        try:
            while True:
                data = await reader.read(4096)
                if not data:
                    break
                for raw, frame in parser.feed_raw(data):
                    self.stats.note_frame(frame, len(raw))
                    if self.influx is not None:
                        self.influx.write_frame(frame)
                    session.write(frame)
                    self._print_frame(frame)
        except asyncio.CancelledError:
            raise
        except Exception as exc:  # noqa: BLE001
            log.warning("client error: %s", exc)
        finally:
            session.close()
            if self.session is session:
                self.session = None
            with self.stats._lock:
                self.stats.clients = 0
            if self.writer is writer:
                self.writer = None
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
            log.info("bridge disconnected")

    def _print_frame(self, frame) -> None:
        if self.quiet:
            return
        if self.full:
            print(json.dumps(frame_to_dict(frame)), flush=True)
            return
        header = frame.header
        if isinstance(frame, ImuFrame):
            payload = {
                "type": "imu",
                "seq": header.sequence_number,
                "rows": len(frame.rows),
                "tick": frame.tick,
                "timestamp": header.timestamp,
            }
        elif isinstance(frame, TemperatureFrame):
            payload = {
                "type": "temperature",
                "seq": header.sequence_number,
                "ambient_c": frame.ambient_c,
                "object_c": frame.object_c,
                "valid": frame.ambient_valid and frame.object_valid,
            }
        elif isinstance(frame, StatusFrame):
            payload = {
                "type": "status",
                "seq": header.sequence_number,
                "led_state": frame.led_state,
                "beacon_active": frame.beacon_active,
                "battery_mv": frame.battery_mv,
            }
        elif isinstance(frame, WeightFrame):
            payload = {
                "type": "weight",
                "seq": header.sequence_number,
                "weight_g": frame.weight_g,
                "stable": frame.stable,
                "calibrated": frame.calibrated,
            }
        else:
            payload = {"type": header.type_name, "seq": header.sequence_number}
        print(json.dumps(payload), flush=True)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Human Demo telemetry receiver")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=9000)
    parser.add_argument("--status-host", default="127.0.0.1")
    parser.add_argument("--status-port", type=int, default=9101)
    parser.add_argument("--no-time-sync", action="store_true")
    parser.add_argument("--quiet", action="store_true")
    parser.add_argument("--full", action="store_true", help="print whole decoded frames")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--influx-url", default=os.environ.get("INFLUX_URL", ""))
    parser.add_argument("--influx-token", default=os.environ.get("INFLUX_TOKEN", ""))
    parser.add_argument("--influx-org", default=os.environ.get("INFLUX_ORG", "human-demo"))
    parser.add_argument("--influx-bucket", default=os.environ.get("INFLUX_BUCKET", "human-demo"))
    sessions = os.environ.get("HUMAN_DEMO_SESSIONS_DIR", "")
    parser.add_argument("--sessions-dir", type=Path, default=Path(sessions) if sessions else None)
    return parser


async def _main_async(args: argparse.Namespace) -> int:
    influx = None
    if args.influx_url and args.influx_token:
        influx = InfluxWriter(
            args.influx_url,
            args.influx_token,
            args.influx_org,
            args.influx_bucket,
        )
    receiver = TelemetryReceiver(
        host=args.host,
        port=args.port,
        status_host=args.status_host,
        status_port=args.status_port,
        time_sync=not args.no_time_sync,
        quiet=args.quiet,
        full=args.full,
        influx=influx,
        sessions_dir=args.sessions_dir,
    )
    try:
        loop = asyncio.get_running_loop()
        for sig in (signal.SIGINT, signal.SIGTERM):
            try:
                loop.add_signal_handler(sig, receiver.stop_event.set)
            except (NotImplementedError, RuntimeError):
                pass
        await receiver.run()
    finally:
        if influx is not None:
            influx.close()
    return 0


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(asctime)s %(levelname)s %(message)s",
    )
    try:
        return asyncio.run(_main_async(args))
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    raise SystemExit(main())
