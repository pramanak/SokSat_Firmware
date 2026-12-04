#!/usr/bin/env python3
"""Human Demo BLE/serial to TCP bridge (COM-02).

Runs natively on the host (Windows WinRT or Ubuntu BlueZ), terminates the BLE
link to the collar, validates incoming frames and forwards them to the
receiver over TCP. Commands travel back over the same TCP connection.

The bridge is never containerised: Docker cannot see the host Bluetooth
adapter. See demo/docs/communication.md.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import logging
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import AsyncIterator, Protocol

ROOT = Path(__file__).resolve().parents[1]  # demo/
sys.path.insert(0, str(ROOT / "server"))

from app.payload import (  # noqa: E402
    FrameStream,
    BleChunkReassembler,
    ImuFrame,
    PayloadError,
    StatusFrame,
    TemperatureFrame,
    decode_frame,
    crc16_ccitt_false,
    encode_imu,
    encode_status,
    encode_temperature,
)

SERVICE_UUID = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
RX_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"
DEFAULT_NAME = "ESP32-IMU"
DEFAULT_SCALE_NAME = "ESP32-SCALE"

log = logging.getLogger("bridge")


@dataclass
class Stats:
    state: str = "starting"
    device: str | None = None
    address: str | None = None
    mtu: int | None = None
    frames: int = 0
    forwarded: int = 0
    bytes: int = 0
    chunks: int = 0
    crc_errors: int = 0
    malformed: int = 0
    dropped: int = 0
    ble_reconnects: int = 0
    tcp_connected: bool = False
    tcp_reconnects: int = 0
    commands: int = 0
    last_frame_mono: float | None = None
    last_error: str | None = None
    seq: dict[str, int] = field(default_factory=dict)
    gaps: dict[str, int] = field(default_factory=dict)
    reboots: dict[str, int] = field(default_factory=dict)
    dev_eui: str | None = None
    _recent: deque[float] = field(default_factory=lambda: deque(maxlen=256), repr=False)
    _lock: threading.Lock = field(default_factory=threading.Lock, repr=False)

    def set_state(self, state: str, **fields: object) -> None:
        with self._lock:
            self.state = state
            for name, value in fields.items():
                setattr(self, name, value)

    def note_chunk(self) -> None:
        with self._lock:
            self.chunks += 1

    def note_frame(self, frame_type: str, sequence: int, size: int,
                   dev_eui: str | None = None) -> None:
        now = time.monotonic()
        with self._lock:
            if dev_eui is not None:
                self.dev_eui = dev_eui
            previous = self.seq.get(frame_type)
            if previous is not None:
                if sequence < previous and previous - sequence < 0x8000:
                    # The collar restarted, so its 16-bit counter restarted too.
                    self.reboots[frame_type] = self.reboots.get(frame_type, 0) + 1
                else:
                    gap = (sequence - previous - 1) % 0x10000
                    self.gaps[frame_type] = self.gaps.get(frame_type, 0) + gap
            self.seq[frame_type] = sequence
            self.frames += 1
            self.bytes += size
            self.last_frame_mono = now
            if self.state == "stale":
                self.state = "connected"
                log.info("frames resumed")
            self._recent.append(now)
            while self._recent and now - self._recent[0] > 2.0:
                self._recent.popleft()

    def note_error(self, kind: str, message: str) -> None:
        with self._lock:
            if kind == "crc":
                self.crc_errors += 1
            else:
                self.malformed += 1
            self.last_error = message

    def snapshot(self) -> dict:
        with self._lock:
            age = (
                None
                if self.last_frame_mono is None
                else int((time.monotonic() - self.last_frame_mono) * 1000)
            )
            rate = len(self._recent) / 2.0
            return {
                "state": self.state,
                "device": self.device,
                "dev_eui": self.dev_eui,
                "address": self.address,
                "mtu": self.mtu,
                "frames": self.frames,
                "forwarded": self.forwarded,
                "bytes": self.bytes,
                "chunks": self.chunks,
                "crc_errors": self.crc_errors,
                "malformed": self.malformed,
                "dropped": self.dropped,
                "ble_reconnects": self.ble_reconnects,
                "tcp_connected": self.tcp_connected,
                "tcp_reconnects": self.tcp_reconnects,
                "commands": self.commands,
                "last_frame_age_ms": age,
                "rate_hz": round(rate, 2),
                "seq": dict(self.seq),
                "gaps": dict(self.gaps),
                "reboots": dict(self.reboots),
                "last_error": self.last_error,
            }


class Transport(Protocol):
    framing: str  # "ble" (chunk envelope) or "raw" (serial)

    async def connect(self) -> None: ...

    def chunks(self) -> AsyncIterator[bytes]: ...

    async def send(self, data: bytes) -> None: ...

    async def close(self) -> None: ...


class BleTransport:
    framing = "ble"

    def __init__(self, name: str = DEFAULT_NAME, address: str | None = None,
                 scan_timeout: float = 15.0) -> None:
        self.name = name
        self.address = address
        self.scan_timeout = scan_timeout
        self.device_name: str | None = None
        self.device_address: str | None = None
        self.mtu: int | None = None
        self._client = None
        self._queue: asyncio.Queue[bytes | None] = asyncio.Queue()
        self._loop: asyncio.AbstractEventLoop | None = None

    async def connect(self) -> None:
        try:
            from bleak import BleakClient, BleakScanner
        except ImportError as exc:
            raise RuntimeError("bleak is not installed (pip install -r tools/host-requirements.txt)") from exc

        self._loop = asyncio.get_running_loop()
        if self.address:
            device = await BleakScanner.find_device_by_address(
                self.address, timeout=self.scan_timeout
            )
        else:
            device = await BleakScanner.find_device_by_filter(
                self._matches, timeout=self.scan_timeout
            )
        if device is None:
            raise RuntimeError(f"{self.name} not found (is the collar advertising?)")

        client = BleakClient(
            device,
            disconnected_callback=lambda _client: self._on_disconnect(),
        )
        await client.connect()
        self._client = client
        self.device_name = device.name or self.name
        self.device_address = getattr(device, "address", None)
        try:
            self.mtu = client.mtu_size
        except Exception:
            self.mtu = None
        self._queue = asyncio.Queue()
        await client.start_notify(TX_UUID, self._on_notify)
        log.info("BLE connected to %s (%s), mtu=%s", self.device_name,
                 self.device_address, self.mtu)

    def _matches(self, device, advertisement) -> bool:
        name = device.name or advertisement.local_name or ""
        if self.name.lower() in name.lower():
            return True
        uuids = [uuid.lower() for uuid in (advertisement.service_uuids or [])]
        return SERVICE_UUID.lower() in uuids

    def _on_notify(self, _characteristic, data: bytearray) -> None:
        loop = self._loop
        if loop is None:
            return
        loop.call_soon_threadsafe(self._queue.put_nowait, bytes(data))

    def _on_disconnect(self) -> None:
        loop = self._loop
        if loop is None:
            return
        try:
            loop.call_soon_threadsafe(self._queue.put_nowait, None)
        except RuntimeError:
            pass

    async def chunks(self) -> AsyncIterator[bytes]:
        while True:
            item = await self._queue.get()
            if item is None:
                raise ConnectionError("BLE disconnected")
            yield item

    async def send(self, data: bytes) -> None:
        if self._client is None or not self._client.is_connected:
            raise ConnectionError("BLE is not connected")
        await self._client.write_gatt_char(RX_UUID, data, response=False)

    async def close(self) -> None:
        client = self._client
        self._client = None
        if client is None:
            return
        try:
            await client.stop_notify(TX_UUID)
        except Exception:
            pass
        try:
            await client.disconnect()
        except Exception:
            pass


class SerialTransport:
    framing = "raw"

    def __init__(self, port: str, baud: int = 115200) -> None:
        self.port = port
        self.baud = baud
        self._serial = None
        self._queue: asyncio.Queue[bytes | None] = asyncio.Queue()
        self._reader: asyncio.Task | None = None

    async def connect(self) -> None:
        try:
            import serial
        except ImportError as exc:
            raise RuntimeError("pyserial is not installed (pip install -r tools/host-requirements.txt)") from exc
        self._serial = serial.Serial(self.port, self.baud, timeout=0.2)
        self._queue = asyncio.Queue()
        self._reader = asyncio.create_task(self._read_loop())
        log.info("serial connected to %s @ %d", self.port, self.baud)

    async def _read_loop(self) -> None:
        while True:
            try:
                data = await asyncio.to_thread(self._serial.read, 4096)
            except Exception as exc:  # noqa: BLE001 - surfaced to the bridge
                await self._queue.put(None)
                log.warning("serial read failed: %s", exc)
                return
            if data:
                await self._queue.put(bytes(data))

    async def chunks(self) -> AsyncIterator[bytes]:
        while True:
            item = await self._queue.get()
            if item is None:
                raise ConnectionError("serial disconnected")
            yield item

    async def send(self, data: bytes) -> None:
        if self._serial is None:
            raise ConnectionError("serial is not open")
        await asyncio.to_thread(self._serial.write, data)
        await asyncio.to_thread(self._serial.flush)

    async def close(self) -> None:
        if self._reader is not None:
            self._reader.cancel()
            self._reader = None
        serial_port = self._serial
        self._serial = None
        if serial_port is not None:
            try:
                serial_port.close()
            except Exception:
                pass


class ReplayTransport:
    """Feeds a capture through the bridge without hardware."""

    def __init__(self, path: Path, interval: float = 1.0, framing: str = "ble",
                 loop: bool = True) -> None:
        self.path = Path(path)
        self.interval = interval
        self.framing = framing
        self.loop = loop
        self.sent: list[str] = []
        self.device_name = "replay"
        self.device_address = str(self.path)
        self.mtu = 247
        self._frames: list[bytes] = []
        self._counts: dict[int, int] = {}

    @staticmethod
    def _split_frames(data: bytes) -> list[bytes]:
        frames: list[bytes] = []
        offset = 0
        while True:
            start = data.find(b"\xA5", offset)
            if start < 0:
                break
            if len(data) < start + 25:
                break
            total = 25 + data[start + 24] + 2
            if len(data) < start + total:
                break
            frames.append(data[start:start + total])
            offset = start + total
        return frames

    @staticmethod
    def _chunk(frame: bytes, size: int = 180) -> list[bytes]:
        pieces = [bytes([0x01]) + frame[:size]]
        rest = frame[size:]
        while rest:
            pieces.append(bytes([0x02]) + rest[:size])
            rest = rest[size:]
        return pieces

    async def connect(self) -> None:
        data = self.path.read_bytes()
        frames = self._split_frames(data)
        if not frames:
            raise RuntimeError(f"no telemetry frames in {self.path}")

        # A capture can repeat frames with the same sequence number. Rebuild
        # each frame with a fresh per-type counter so replay looks like a live
        # stream and the receiver's gap statistics stay meaningful.
        counters: dict[int, int] = {}
        rebuilt: list[bytes] = []
        for raw in frames:
            frame = decode_frame(raw)
            kind = frame.header.type
            sequence = counters.get(kind, frame.header.sequence_number)
            counters[kind] = (sequence + 1) % 0x10000
            header = frame.header
            if isinstance(frame, ImuFrame):
                raw = encode_imu(
                    header.device_id, sequence, header.timestamp, header.uptime_ms,
                    frame.tick, frame.rows, header.flags,
                )
            elif isinstance(frame, TemperatureFrame):
                raw = encode_temperature(
                    header.device_id, sequence, header.timestamp, header.uptime_ms,
                    frame.ambient_c, frame.object_c, frame.sensor_status, header.flags,
                )
            elif isinstance(frame, StatusFrame):
                raw = encode_status(
                    header.device_id, sequence, header.timestamp, header.uptime_ms,
                    frame.led_state, frame.beacon_flags, frame.flashes_total,
                    frame.flashes_remaining, frame.last_command, frame.last_result,
                    frame.battery_mv, frame.error_code, header.flags,
                )
            rebuilt.append(raw)

        self._frames = rebuilt
        self._counts = {}
        for frame in rebuilt:
            kind = frame[2]
            self._counts[kind] = self._counts.get(kind, 0) + 1
        log.info("replay loaded %d frames from %s", len(rebuilt), self.path)

    @staticmethod
    def _with_sequence_and_time(frame: bytes, sequence: int, timestamp: int) -> bytes:
        data = bytearray(frame)
        data[10:12] = (sequence % 0x10000).to_bytes(2, "big")
        data[12:20] = (timestamp & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "big")
        data[-2:] = crc16_ccitt_false(bytes(data[:-2])).to_bytes(2, "big")
        return bytes(data)

    async def chunks(self) -> AsyncIterator[bytes]:
        offsets: dict[int, int] = {}
        replay_now = int(time.time() * 1000)
        while True:
            for frame in self._frames:
                kind = frame[2]
                sequence = int.from_bytes(frame[10:12], "big") + offsets.get(kind, 0)
                # Give replay frames a current, strictly increasing timeline so
                # InfluxDB does not merge points that share a capture timestamp.
                patched = self._with_sequence_and_time(frame, sequence, replay_now)
                period_ms = 680 if kind == 0x01 else 1000
                replay_now += period_ms
                if self.framing == "ble":
                    for chunk in self._chunk(patched):
                        yield chunk
                else:
                    yield patched
                # interval is a time scale: 1.0 replays in real time.
                await asyncio.sleep((period_ms / 1000.0) * self.interval)
            for kind, count in self._counts.items():
                offsets[kind] = offsets.get(kind, 0) + count
            if not self.loop:
                return

    async def send(self, data: bytes) -> None:
        self.sent.append(data.decode("utf-8", errors="replace").strip())

    async def close(self) -> None:
        return


class _StatusHandler(BaseHTTPRequestHandler):
    bridge: "Bridge"

    def do_GET(self) -> None:  # noqa: N802 - http.server API
        if self.path != "/status":
            self.send_error(404)
            return
        self._respond(200, self.bridge.status())

    def do_POST(self) -> None:  # noqa: N802 - http.server API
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
        self.bridge.queue_command(command)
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


@dataclass
class Link:
    """One BLE/serial device feeding the bridge (collar or weight station)."""

    label: str
    transport: Transport
    stats: Stats = field(default_factory=Stats)
    reassembler: BleChunkReassembler = field(default_factory=BleChunkReassembler)
    stream: FrameStream = field(default_factory=FrameStream)
    first_ble: bool = True


class Bridge:
    def __init__(self, transport: Transport, tcp_host: str = "127.0.0.1",
                 tcp_port: int = 9000, status_host: str = "127.0.0.1",
                 status_port: int | None = 9100, stale_seconds: float = 5.0,
                 reconnect_base: float = 1.0, reconnect_max: float = 10.0,
                 scale_transport: Transport | None = None,
                 scale_label: str = DEFAULT_SCALE_NAME) -> None:
        self.tcp_host = tcp_host
        self.tcp_port = tcp_port
        self.status_host = status_host
        self.status_port = status_port
        self.stale_seconds = stale_seconds
        self.reconnect_base = reconnect_base
        self.reconnect_max = reconnect_max

        primary_label = (
            getattr(transport, "device_name", None)
            or getattr(transport, "name", None)
            or DEFAULT_NAME
        )
        self.stats = Stats()
        self.link = Link(primary_label, transport, self.stats)
        self.links: list[Link] = [self.link]
        self.scale_link: Link | None = None
        if scale_transport is not None:
            self.scale_link = Link(scale_label, scale_transport)
            self.links.append(self.scale_link)

        # Backwards-compatible aliases for the single-link code paths.
        self.transport = transport
        self.reassembler = self.link.reassembler
        self.stream = self.link.stream

        self.frame_queue: asyncio.Queue[bytes] = asyncio.Queue(maxsize=256)
        self.command_queue: asyncio.Queue[tuple[int, str]] = asyncio.Queue()
        self.stop_event = asyncio.Event()
        self.loop: asyncio.AbstractEventLoop | None = None
        self._tasks: list[asyncio.Task] = []
        self._writer: asyncio.StreamWriter | None = None
        self._http_server: ThreadingHTTPServer | None = None
        self._first_tcp = True

    # -- lifecycle -----------------------------------------------------
    async def start(self) -> None:
        self.loop = asyncio.get_running_loop()
        if self.status_port is not None:
            self._start_status_server()
        self._tasks = [
            asyncio.create_task(
                self._transport_loop(index, link), name=f"bridge-transport-{index}"
            )
            for index, link in enumerate(self.links)
        ]
        self._tasks.extend([
            asyncio.create_task(self._tcp_loop(), name="bridge-tcp"),
            asyncio.create_task(self._command_loop(), name="bridge-command"),
            asyncio.create_task(self._stale_loop(), name="bridge-stale"),
        ])

    async def wait(self) -> None:
        await self.stop_event.wait()

    async def stop(self) -> None:
        self.stop_event.set()
        for task in self._tasks:
            task.cancel()
        for task in self._tasks:
            try:
                await task
            except (asyncio.CancelledError, Exception):
                pass
        self._tasks.clear()
        for link in self.links:
            try:
                await link.transport.close()
            except Exception:
                pass
        if self._writer is not None:
            self._writer.close()
            try:
                await self._writer.wait_closed()
            except Exception:
                pass
            self._writer = None
        if self._http_server is not None:
            self._http_server.shutdown()
            self._http_server.server_close()
            self._http_server = None

    async def run(self) -> None:
        await self.start()
        try:
            await self.wait()
        finally:
            await self.stop()

    # -- status --------------------------------------------------------
    def status(self) -> dict:
        snapshot = self.stats.snapshot()
        if len(self.links) > 1:
            labels: dict[str, dict] = {}
            for index, link in enumerate(self.links):
                label = link.label
                if label in labels:
                    label = f"{label}#{index}"
                link_status = link.stats.snapshot()
                link_status["tcp_connected"] = self.stats.tcp_connected
                labels[label] = link_status
            snapshot["links"] = labels
        return snapshot

    def _resolve_target(self, command: str) -> tuple[int, str] | None:
        text = command.strip()
        lower = text.lower()
        if lower.startswith("scale:"):
            return (1, text[6:].strip()) if self.scale_link else None
        if lower.startswith("collar:"):
            return 0, text[7:].strip()
        if lower.startswith("tare") or lower.startswith("cal:"):
            return (1, text) if self.scale_link else None
        return 0, text

    def queue_command(self, command: str) -> None:
        if self.loop is None:
            return
        command = command.strip()
        if not command:
            return
        target = self._resolve_target(command)
        if target is None:
            log.warning("no link for command %r (scale not connected)", command)
            return
        index, routed = target
        if not routed:
            return
        self.loop.call_soon_threadsafe(
            self.command_queue.put_nowait, (index, routed)
        )

    def _enqueue_link(self, index: int, command: str) -> None:
        self.command_queue.put_nowait((index, command))

    def _start_status_server(self) -> None:
        handler = type("BoundStatusHandler", (_StatusHandler,), {"bridge": self})
        server = ThreadingHTTPServer((self.status_host, self.status_port), handler)
        self.status_port = server.server_address[1]
        thread = threading.Thread(
            target=server.serve_forever, name="bridge-status", daemon=True
        )
        thread.start()
        self._http_server = server
        log.info("bridge status on http://%s:%d/status", self.status_host, self.status_port)

    # -- BLE/serial side -----------------------------------------------
    async def _transport_loop(self, index: int, link: Link) -> None:
        backoff = self.reconnect_base
        while not self.stop_event.is_set():
            link.stats.set_state("scanning")
            try:
                await link.transport.connect()
                if link.first_ble:
                    link.first_ble = False
                else:
                    with link.stats._lock:
                        link.stats.ble_reconnects += 1
                link.stats.set_state(
                    "connected",
                    device=getattr(link.transport, "device_name", None),
                    address=getattr(link.transport, "device_address", None),
                    mtu=getattr(link.transport, "mtu", None),
                    last_error=None,
                )
                backoff = self.reconnect_base
                self._enqueue_link(index, f"TIME:{int(time.time() * 1000)}")
                async for chunk in link.transport.chunks():
                    self._handle_chunk(link, chunk)
                raise ConnectionError("transport ended")
            except asyncio.CancelledError:
                raise
            except Exception as exc:  # noqa: BLE001 - link errors are expected
                link.stats.set_state("disconnected", last_error=str(exc))
                log.warning("%s link down: %s (retry in %.1fs)", link.label, exc, backoff)
                try:
                    await link.transport.close()
                except Exception:
                    pass
                await asyncio.sleep(backoff)
                backoff = min(backoff * 2.0, self.reconnect_max)

    def _handle_chunk(self, link: Link, chunk: bytes) -> None:
        link.stats.note_chunk()
        uses_envelope = (
            getattr(link.transport, "framing", "ble") == "ble"
            and chunk
            and chunk[0] in (BleChunkReassembler.START, BleChunkReassembler.CONTINUE)
        )
        if uses_envelope:
            for raw in link.reassembler.feed(chunk):
                try:
                    frame = decode_frame(raw)
                except PayloadError as exc:
                    link.stats.note_error(
                        "crc" if "crc" in str(exc).lower() else "malformed", str(exc)
                    )
                    continue
                self._forward_frame(link, raw, frame)
        else:
            # A notification that fits one BLE packet carries the bare frame, as
            # described in telemetry-payload.md; the envelope only appears when
            # the collar has to split a frame across packets.
            for raw, frame in link.stream.feed_raw(chunk):
                self._forward_frame(link, raw, frame)

    def _forward_frame(self, link: Link, raw: bytes, frame) -> None:
        link.stats.note_frame(
            frame.header.type_name, frame.header.sequence_number, len(raw),
            frame.header.dev_eui,
        )
        if self.stats.tcp_connected:
            try:
                self.frame_queue.put_nowait(raw)
                with link.stats._lock:
                    link.stats.forwarded += 1
            except asyncio.QueueFull:
                with link.stats._lock:
                    link.stats.dropped += 1
        else:
            with link.stats._lock:
                link.stats.dropped += 1

    # -- TCP side ------------------------------------------------------
    async def _tcp_loop(self) -> None:
        backoff = self.reconnect_base
        while not self.stop_event.is_set():
            try:
                reader, writer = await asyncio.open_connection(self.tcp_host, self.tcp_port)
                self._writer = writer
                with self.stats._lock:
                    self.stats.tcp_connected = True
                    if self._first_tcp:
                        self._first_tcp = False
                    else:
                        self.stats.tcp_reconnects += 1
                backoff = self.reconnect_base
                log.info("receiver connected at %s:%d", self.tcp_host, self.tcp_port)
                for index in range(len(self.links)):
                    self._enqueue_link(index, f"TIME:{int(time.time() * 1000)}")
                reader_task = asyncio.create_task(self._read_commands(reader))
                try:
                    while not self.stop_event.is_set():
                        raw = await self.frame_queue.get()
                        writer.write(raw)
                        await writer.drain()
                finally:
                    reader_task.cancel()
                    try:
                        await reader_task
                    except (asyncio.CancelledError, Exception):
                        pass
            except asyncio.CancelledError:
                raise
            except Exception as exc:  # noqa: BLE001 - receiver may restart
                log.warning("receiver link down: %s (retry in %.1fs)", exc, backoff)
                with self.stats._lock:
                    self.stats.tcp_connected = False
                while not self.frame_queue.empty():
                    self.frame_queue.get_nowait()
                await asyncio.sleep(backoff)
                backoff = min(backoff * 2.0, self.reconnect_max)
            finally:
                writer = self._writer
                self._writer = None
                if writer is not None:
                    writer.close()
                    try:
                        await writer.wait_closed()
                    except Exception:
                        pass

    async def _read_commands(self, reader: asyncio.StreamReader) -> None:
        while True:
            line = await reader.readline()
            if not line:
                raise ConnectionError("receiver closed the command channel")
            command = line.decode("utf-8", errors="replace").strip()
            if not command:
                continue
            log.info("command from receiver: %s", command)
            target = self._resolve_target(command)
            if target is None:
                log.warning("no link for command %r (scale not connected)", command)
                continue
            index, routed = target
            if routed:
                await self.command_queue.put((index, routed))

    async def _command_loop(self) -> None:
        while True:
            index, command = await self.command_queue.get()
            if not 0 <= index < len(self.links):
                log.warning("command %r has no link", command)
                continue
            link = self.links[index]
            try:
                await link.transport.send((command + "\n").encode())
                with link.stats._lock:
                    link.stats.commands += 1
            except Exception as exc:  # noqa: BLE001
                log.warning("command %r failed on %s: %s", command, link.label, exc)

    async def _stale_loop(self) -> None:
        while True:
            await asyncio.sleep(0.5)
            for link in self.links:
                with link.stats._lock:
                    last = link.stats.last_frame_mono
                    state = link.stats.state
                if last is None or state not in ("connected", "stale"):
                    continue
                age = time.monotonic() - last
                if state == "connected" and age > self.stale_seconds:
                    link.stats.set_state("stale")
                    log.warning(
                        "%s: no frame for %.1fs - marking stale", link.label, age
                    )
                elif state == "stale" and age <= self.stale_seconds:
                    link.stats.set_state("connected")
                    log.info("%s: frames resumed", link.label)


def _build_transport(args: argparse.Namespace) -> Transport:
    if args.transport == "ble":
        return BleTransport(args.name, args.address, args.scan_timeout)
    if args.transport == "serial":
        if not args.serial_port:
            raise SystemExit("--serial-port is required for --transport serial")
        return SerialTransport(args.serial_port, args.baud)
    if not args.replay_file:
        raise SystemExit("--replay-file is required for --transport replay")
    return ReplayTransport(args.replay_file, args.replay_interval)


def _build_scale_transport(args: argparse.Namespace) -> Transport | None:
    if not args.scale:
        return None
    if args.transport != "ble":
        raise SystemExit("--scale is only supported with --transport ble")
    return BleTransport(args.scale_name, args.scale_address, args.scan_timeout)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Human Demo BLE/serial to TCP bridge")
    parser.add_argument("--transport", choices=("ble", "serial", "replay"), default="ble")
    parser.add_argument("--name", default=DEFAULT_NAME, help="advertised device name")
    parser.add_argument("--address", help="BLE address override")
    parser.add_argument("--scale", action="store_true",
                        help="also connect the weight station over BLE")
    parser.add_argument("--scale-name", default=DEFAULT_SCALE_NAME,
                        help="advertised weight-station name")
    parser.add_argument("--scale-address", help="weight-station BLE address override")
    parser.add_argument("--serial-port", help="COM5 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--replay-file", type=Path, help="capture with raw frames")
    parser.add_argument("--replay-interval", type=float, default=1.0,
                        help="replay time scale: 1.0 = real time")
    parser.add_argument("--tcp-host", default="127.0.0.1")
    parser.add_argument("--tcp-port", type=int, default=9000)
    parser.add_argument("--status-host", default="127.0.0.1")
    parser.add_argument("--status-port", type=int, default=9100)
    parser.add_argument("--scan-timeout", type=float, default=15.0)
    parser.add_argument("--stale-seconds", type=float, default=5.0)
    parser.add_argument("--reconnect-base", type=float, default=1.0)
    parser.add_argument("--verbose", action="store_true")
    return parser


async def _main_async(args: argparse.Namespace) -> int:
    transport = _build_transport(args)
    scale_transport = _build_scale_transport(args)
    bridge = Bridge(
        transport,
        tcp_host=args.tcp_host,
        tcp_port=args.tcp_port,
        status_host=args.status_host,
        status_port=args.status_port,
        stale_seconds=args.stale_seconds,
        reconnect_base=args.reconnect_base,
        scale_transport=scale_transport,
        scale_label=args.scale_name,
    )
    await bridge.run()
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
