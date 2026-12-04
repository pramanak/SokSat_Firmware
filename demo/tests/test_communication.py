"""COM-02 communication tests: bridge <-> receiver over loopback, no hardware."""

from __future__ import annotations

import asyncio
import json
import sys
import tempfile
import time
import unittest
from pathlib import Path
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from app.payload import (  # noqa: E402
    BleChunkReassembler,
    decode_frame,
    encode_temperature,
)
from bridge import Bridge, ReplayTransport  # noqa: E402
from receiver import TelemetryReceiver  # noqa: E402


def fetch_json(url: str, method: str = "GET", body: str | None = None) -> dict:
    request = Request(url, method=method, data=body.encode() if body else None)
    if body is not None:
        request.add_header("Content-Type", "text/plain")
    with urlopen(request, timeout=2.0) as response:
        return json.loads(response.read())


def ble_chunks(frame: bytes, size: int = 180) -> list[bytes]:
    pieces = [bytes([0x01]) + frame[:size]]
    rest = frame[size:]
    while rest:
        pieces.append(bytes([0x02]) + rest[:size])
        rest = rest[size:]
    return pieces


class FakeTransport:
    framing = "ble"

    def __init__(self) -> None:
        self.queue: asyncio.Queue[bytes | None] = asyncio.Queue()
        self.sent: list[str] = []
        self.connects = 0
        self.device_name = "fake-collar"
        self.device_address = "00:11:22:33:44:55"
        self.mtu = 247

    async def connect(self) -> None:
        self.connects += 1

    async def chunks(self):
        while True:
            item = await self.queue.get()
            if item is None:
                raise ConnectionError("fake disconnect")
            yield item

    async def send(self, data: bytes) -> None:
        self.sent.append(data.decode())

    async def close(self) -> None:
        return


class FakeInflux:
    def __init__(self) -> None:
        self.frames: list = []
        self.closed = False

    def write_frame(self, frame) -> None:
        self.frames.append(frame)

    def close(self) -> None:
        self.closed = True

    def status(self) -> dict:
        return {
            "enabled": True,
            "points": len(self.frames),
            "buffered": 0,
            "errors": 0,
            "last_error": None,
        }


class CommunicationTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        self.influx = FakeInflux()
        self.receiver = TelemetryReceiver(
            host="127.0.0.1",
            port=0,
            status_host="127.0.0.1",
            status_port=0,
            time_sync=True,
            quiet=True,
            influx=self.influx,
            sessions_dir=Path(self.tempdir.name),
        )
        await self.receiver.start()
        self.transport = FakeTransport()
        self.bridge = Bridge(
            self.transport,
            tcp_host="127.0.0.1",
            tcp_port=self.receiver.port,
            status_host="127.0.0.1",
            status_port=0,
            stale_seconds=0.2,
            reconnect_base=0.01,
            reconnect_max=0.05,
        )
        await self.bridge.start()
        await self.wait_until(
            lambda: self.bridge.stats.tcp_connected and self.receiver.stats.clients == 1,
            2.0,
        )

    async def asyncTearDown(self) -> None:
        await self.bridge.stop()
        await self.receiver.stop()
        self.tempdir.cleanup()

    async def wait_until(self, predicate, timeout: float = 2.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            await asyncio.sleep(0.01)
        self.fail("condition not met in time")

    async def push(self, hex_text: str) -> None:
        for chunk in ble_chunks(bytes.fromhex(hex_text)):
            await self.transport.queue.put(chunk)

    async def test_multiple_frames_forwarded_intact(self) -> None:
        await self.push(golden.IMU_HEX)
        await self.push(golden.TEMPERATURE_HEX)
        await self.push(golden.STATUS_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 3)

        stats = self.receiver.stats
        self.assertEqual(stats.counts.get("imu"), 1)
        self.assertEqual(stats.counts.get("temperature"), 1)
        self.assertEqual(stats.counts.get("status"), 1)
        self.assertEqual(stats.last["imu"]["seq"], 1234)
        self.assertEqual(stats.last["imu"]["rows"], 17)
        self.assertAlmostEqual(stats.last["imu"]["az_g"], 1.1752, places=3)
        self.assertEqual(stats.last["temperature"]["seq"], 42)
        self.assertAlmostEqual(stats.last["temperature"]["ambient_c"], 23.45, places=2)
        self.assertEqual(stats.last["status"]["seq"], 7)
        self.assertTrue(stats.last["status"]["beacon_active"])
        self.assertGreaterEqual(self.bridge.stats.forwarded, 3)
        self.assertEqual(stats.gaps, {})

    async def test_sequence_restart_is_a_reboot_not_a_gap(self) -> None:
        base = decode_frame(bytes.fromhex(golden.TEMPERATURE_HEX))
        await self.push(golden.TEMPERATURE_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 1)

        rebooted = encode_temperature(
            base.header.device_id,
            1,
            base.header.timestamp,
            base.header.uptime_ms,
            base.ambient_c,
            base.object_c,
            base.sensor_status,
            base.header.flags,
        )
        await self.push(rebooted.hex())
        await self.wait_until(lambda: self.receiver.stats.frames >= 2)

        stats = self.receiver.stats
        self.assertEqual(stats.gaps.get("temperature", 0), 0)
        self.assertEqual(stats.reboots.get("temperature"), 1)

    async def test_frame_without_envelope_is_forwarded(self) -> None:
        # At MTU 247 a whole frame fits one notification and the collar sends it
        # bare, without the 0x01/0x02 chunk envelope.
        await self.transport.queue.put(bytes.fromhex(golden.TEMPERATURE_HEX))
        await self.wait_until(lambda: self.receiver.stats.frames >= 1)

        self.assertEqual(self.receiver.stats.counts.get("temperature"), 1)
        self.assertAlmostEqual(
            self.receiver.stats.last["temperature"]["ambient_c"], 23.45, places=2
        )

    async def test_receiver_stores_frames_and_sessions(self) -> None:
        await self.push(golden.IMU_HEX)
        await self.push(golden.TEMPERATURE_HEX)
        await self.push(golden.STATUS_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 3)

        self.assertEqual(len(self.influx.frames), 3)
        files = list(Path(self.tempdir.name).glob("*.jsonl"))
        self.assertEqual(len(files), 1)
        lines = files[0].read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(lines), 3)
        first = json.loads(lines[0])
        self.assertEqual(first["frame"]["header"]["type_name"], "imu")

        status = await asyncio.to_thread(
            fetch_json, f"http://127.0.0.1:{self.receiver.status_port}/status"
        )
        self.assertTrue(status["influx"]["enabled"])
        self.assertEqual(status["influx"]["points"], 3)
        self.assertTrue(status["session_file"].endswith(".jsonl"))

    async def test_bridge_status_endpoint(self) -> None:
        await self.push(golden.TEMPERATURE_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 1)
        status = await asyncio.to_thread(
            fetch_json, f"http://127.0.0.1:{self.bridge.status_port}/status"
        )
        self.assertEqual(status["state"], "connected")
        self.assertEqual(status["device"], "fake-collar")
        self.assertGreaterEqual(status["frames"], 1)
        self.assertTrue(status["tcp_connected"])

    async def test_bridge_command_reaches_transport(self) -> None:
        await self.wait_until(
            lambda: any(item.startswith("TIME:") for item in self.transport.sent), 2.0
        )
        response = await asyncio.to_thread(
            fetch_json,
            f"http://127.0.0.1:{self.bridge.status_port}/command",
            "POST",
            "BEACON:5",
        )
        self.assertEqual(response["queued"], "BEACON:5")
        await self.wait_until(
            lambda: any(item.strip() == "BEACON:5" for item in self.transport.sent), 2.0
        )

    async def test_receiver_command_round_trip(self) -> None:
        await self.wait_until(lambda: self.receiver.writer is not None, 2.0)
        response = await asyncio.to_thread(
            fetch_json,
            f"http://127.0.0.1:{self.receiver.status_port}/command",
            "POST",
            "PRED:walking",
        )
        self.assertEqual(response["queued"], "PRED:walking")
        await self.wait_until(
            lambda: any(item.strip() == "PRED:walking" for item in self.transport.sent), 2.0
        )

    async def test_bad_crc_is_dropped(self) -> None:
        corrupted = bytearray(bytes.fromhex(golden.TEMPERATURE_HEX))
        corrupted[26] ^= 0xFF
        await self.push(bytes(corrupted).hex())
        await asyncio.sleep(0.15)
        self.assertGreaterEqual(self.bridge.stats.crc_errors, 1)
        self.assertEqual(self.receiver.stats.frames, 0)

    async def test_disconnect_reconnects_and_resumes(self) -> None:
        await self.push(golden.TEMPERATURE_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 1)
        connects_before = self.transport.connects

        await self.transport.queue.put(None)
        await self.wait_until(lambda: self.transport.connects > connects_before, 2.0)
        await self.wait_until(lambda: self.bridge.stats.state == "connected", 1.0)

        await self.push(golden.STATUS_HEX)
        await self.wait_until(lambda: self.receiver.stats.frames >= 2, 2.0)
        self.assertGreaterEqual(self.bridge.stats.ble_reconnects, 1)

    async def test_stale_state_clears_on_new_frame(self) -> None:
        await self.push(golden.TEMPERATURE_HEX)
        await self.wait_until(lambda: self.bridge.stats.state == "connected")
        await self.wait_until(lambda: self.bridge.stats.state == "stale", 2.0)

        await self.push(golden.STATUS_HEX)
        await self.wait_until(lambda: self.bridge.stats.state == "connected", 2.0)

    async def test_replay_sequence_continuity(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            capture = Path(temp_dir) / "capture.bin"
            capture.write_bytes(bytes.fromhex(golden.IMU_HEX) * 3)
            transport = ReplayTransport(capture, interval=0.0, loop=False)
            await transport.connect()

            reassembler = BleChunkReassembler()
            sequences: list[int] = []
            timestamps: list[int] = []
            async for chunk in transport.chunks():
                for raw in reassembler.feed(chunk):
                    frame = decode_frame(raw)
                    sequences.append(frame.header.sequence_number)
                    timestamps.append(frame.header.timestamp)
                if len(sequences) >= 3:
                    break

        self.assertEqual(sequences, [1234, 1235, 1236])
        self.assertEqual(len(set(timestamps)), 3)
        self.assertEqual(timestamps, sorted(timestamps))


class MultiDeviceTests(unittest.IsolatedAsyncioTestCase):
    """Bridge with a collar and a weight station on two BLE links."""

    async def asyncSetUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        self.influx = FakeInflux()
        self.receiver = TelemetryReceiver(
            host="127.0.0.1",
            port=0,
            status_host="127.0.0.1",
            status_port=0,
            time_sync=True,
            quiet=True,
            influx=self.influx,
            sessions_dir=Path(self.tempdir.name),
        )
        await self.receiver.start()
        self.collar = FakeTransport()
        self.scale = FakeTransport()
        self.scale.device_name = "fake-scale"
        self.bridge = Bridge(
            self.collar,
            tcp_host="127.0.0.1",
            tcp_port=self.receiver.port,
            status_host="127.0.0.1",
            status_port=0,
            stale_seconds=0.2,
            reconnect_base=0.01,
            reconnect_max=0.05,
            scale_transport=self.scale,
            scale_label="fake-scale",
        )
        await self.bridge.start()
        await self.wait_until(
            lambda: self.bridge.stats.tcp_connected and self.receiver.stats.clients == 1,
            2.0,
        )

    async def asyncTearDown(self) -> None:
        await self.bridge.stop()
        await self.receiver.stop()
        self.tempdir.cleanup()

    async def wait_until(self, predicate, timeout: float = 2.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            await asyncio.sleep(0.01)
        self.fail("condition not met in time")

    async def push(self, transport: FakeTransport, hex_text: str) -> None:
        for chunk in ble_chunks(bytes.fromhex(hex_text)):
            await transport.queue.put(chunk)

    async def test_weight_uses_scale_link_and_reaches_receiver(self) -> None:
        await self.push(self.scale, golden.WEIGHT_HEX)
        await self.wait_until(lambda: self.bridge.scale_link.stats.frames == 1)
        self.assertEqual(self.bridge.stats.frames, 0)
        await self.wait_until(
            lambda: self.receiver.stats.counts.get("weight") == 1
        )
        self.assertEqual(self.receiver.stats.last["weight"]["weight_g"], 48750)

        status = self.bridge.status()
        self.assertIn("links", status)
        self.assertEqual(status["links"]["fake-scale"]["frames"], 1)
        self.assertEqual(status["links"]["fake-collar"]["frames"], 0)
        self.assertEqual(status["links"]["fake-scale"]["dev_eui"], "3076f5fffef4187a")

    async def test_commands_are_routed_per_device(self) -> None:
        url = f"http://127.0.0.1:{self.bridge.status_port}/command"
        await asyncio.to_thread(fetch_json, url, "POST", "TARE")
        await asyncio.to_thread(fetch_json, url, "POST", "BEACON:5")
        await asyncio.to_thread(fetch_json, url, "POST", "SCALE:CAL:1000")

        await self.wait_until(
            lambda: any(item.strip() == "TARE" for item in self.scale.sent)
        )
        await self.wait_until(
            lambda: any(item.strip() == "BEACON:5" for item in self.collar.sent)
        )
        await self.wait_until(
            lambda: any(item.strip() == "CAL:1000" for item in self.scale.sent)
        )
        self.assertFalse(any("BEACON" in item for item in self.scale.sent))


if __name__ == "__main__":
    unittest.main()
