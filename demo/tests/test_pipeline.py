"""Tests for the DATA-03 live pipeline (TCP ingestion, state, activity)."""

from __future__ import annotations

import asyncio
import json
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from app.live import LivePipeline, Settings  # noqa: E402
from app.payload import decode_frame, encode_temperature  # noqa: E402


class FakeInflux:
    def __init__(self) -> None:
        self.frames: list = []
        self.activities: list[tuple[dict, str | None]] = []
        self.closed = False

    def write_frame(self, frame) -> None:
        self.frames.append(frame)

    def write_activity(self, activity: dict, device_id: str | None = None) -> None:
        self.activities.append((activity, device_id))

    def status(self) -> dict:
        return {
            "enabled": True,
            "points": len(self.frames) + len(self.activities),
            "buffered": 0,
            "errors": 0,
            "last_error": None,
        }

    def close(self) -> None:
        self.closed = True


class PipelineTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        self.influx = FakeInflux()
        settings = Settings(
            tcp_host="127.0.0.1",
            tcp_port=0,
            sessions_dir=Path(self.tempdir.name),
            influx_url="",
            influx_token="",
        )
        self.pipeline = LivePipeline(settings, influx=self.influx)
        await self.pipeline.start()

    async def asyncTearDown(self) -> None:
        await self.pipeline.stop()
        self.tempdir.cleanup()

    async def wait_until(self, predicate, timeout: float = 2.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            await asyncio.sleep(0.01)
        self.fail("condition not met in time")

    async def test_frames_update_telemetry_and_influx(self) -> None:
        self.pipeline.feed_bytes(bytes.fromhex(golden.IMU_HEX))
        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        self.pipeline.feed_bytes(bytes.fromhex(golden.STATUS_HEX))

        status = self.pipeline.status()
        self.assertEqual(status["link"]["counts"]["imu"], 1)
        self.assertEqual(status["link"]["counts"]["temperature"], 1)
        self.assertEqual(status["link"]["counts"]["status"], 1)
        self.assertEqual(status["telemetry"]["imu"]["rows"][0]["ax_g"], 0.0)
        self.assertAlmostEqual(status["telemetry"]["temperature"]["ambient_c"], 23.45, places=2)
        self.assertTrue(status["telemetry"]["status"]["beacon_active"])
        self.assertEqual(len(self.influx.frames), 3)
        self.assertEqual(status["contract"], "1.0")

    @staticmethod
    def temperature_with_sequence(sequence: int) -> bytes:
        base = decode_frame(bytes.fromhex(golden.TEMPERATURE_HEX))
        return encode_temperature(
            base.header.device_id,
            sequence,
            base.header.timestamp,
            base.header.uptime_ms,
            base.ambient_c,
            base.object_c,
            base.sensor_status,
            base.header.flags,
        )

    async def test_sequence_restart_is_a_reboot_not_a_gap(self) -> None:
        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        self.pipeline.feed_bytes(self.temperature_with_sequence(1))

        link = self.pipeline.status()["link"]
        self.assertEqual(link["gaps"].get("temperature", 0), 0)
        self.assertEqual(link["reboots"], {"temperature": 1})

    async def test_sequence_wrap_is_a_gap_not_a_reboot(self) -> None:
        self.pipeline.feed_bytes(self.temperature_with_sequence(65534))
        self.pipeline.feed_bytes(self.temperature_with_sequence(1))

        link = self.pipeline.status()["link"]
        self.assertEqual(link["gaps"]["temperature"], 2)
        self.assertEqual(link["reboots"], {})

    async def test_weight_frame_is_stored_and_paired(self) -> None:
        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        self.pipeline.feed_bytes(bytes.fromhex(golden.WEIGHT_HEX))

        status = self.pipeline.status()
        self.assertEqual(status["link"]["counts"]["weight"], 1)
        weight = status["telemetry"]["weight"]
        self.assertEqual(weight["weight_g"], 48750)
        self.assertEqual(weight["raw_counts"], 1234567)
        self.assertTrue(weight["stable"])
        self.assertTrue(status["weight_pairing"]["paired"])
        self.assertEqual(status["weight_pairing"]["delta_s"], 0.0)
        self.assertIn("3076f5fffef4187a", status["devices"])
        self.assertIn("weight", status["devices"]["3076f5fffef4187a"]["latest"])
        self.assertEqual(status["devices"]["3076f5fffef4187a"]["device_id"], "3076f5f4187a")
        self.assertEqual(len(self.influx.frames), 2)

    async def test_weight_without_collar_is_unpaired(self) -> None:
        self.pipeline.feed_bytes(bytes.fromhex(golden.WEIGHT_HEX))
        status = self.pipeline.status()
        self.assertFalse(status["weight_pairing"]["paired"])
        self.assertEqual(status["weight_pairing"]["reason"], "no_collar")

    async def test_registry_metadata_is_exposed(self) -> None:
        path = Path(self.tempdir.name) / "devices.json"
        path.write_text(
            json.dumps(
                {
                    "devices": [
                        {
                            "dev_eui": "3076F5FFFEF4187A",
                            "role": "collar",
                            "label": "Collar 01",
                        }
                    ]
                }
            ),
            encoding="utf-8",
        )
        self.pipeline.registry = LivePipeline._load_registry(path)
        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))

        status = self.pipeline.status()
        device = status["devices"]["3076f5fffef4187a"]
        self.assertEqual(device["role"], "collar")
        self.assertEqual(device["label"], "Collar 01")
        self.assertEqual(status["link"]["dev_eui"], "3076f5fffef4187a")

    async def test_tcp_bridge_commands_and_session(self) -> None:
        reader, writer = await asyncio.open_connection("127.0.0.1", self.pipeline.tcp_port)
        writer.write(bytes.fromhex(golden.IMU_HEX))
        await writer.drain()
        await self.wait_until(lambda: self.pipeline.status()["link"]["frames"] >= 1)

        status = self.pipeline.status()
        self.assertEqual(status["link"]["state"], "connected")
        self.assertEqual(status["link"]["device_id"], "3076f5f4187a")

        await self.pipeline.send_command("PRED:walking")
        line = await asyncio.wait_for(reader.readline(), 1.0)
        self.assertEqual(line.decode().strip(), "PRED:walking")

        self.pipeline.set_activity("walking", 0.87, probs={"walking": 0.87})
        files = list(Path(self.tempdir.name).glob("*.jsonl"))
        self.assertEqual(len(files), 1)
        lines = [json.loads(item) for item in files[0].read_text().splitlines()]
        self.assertEqual(lines[0]["frame"]["header"]["type_name"], "imu")
        self.assertEqual(lines[-1]["type"], "activity")
        self.assertEqual(lines[-1]["activity"]["label"], "walking")

        writer.close()
        await writer.wait_closed()
        await self.wait_until(lambda: self.pipeline.status()["link"]["state"] == "disconnected")

    async def test_activity_is_reported_and_written(self) -> None:
        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        result = self.pipeline.set_activity(
            "walking", 0.9, probs={"walking": 0.9}, metrics={"window": 3}
        )
        self.assertEqual(result["label"], "walking")
        status = self.pipeline.status()
        self.assertEqual(status["activity"]["label"], "walking")
        self.assertEqual(status["activity"]["confidence"], 0.9)
        self.assertEqual(status["activity"]["source"], "external")
        self.assertEqual(len(self.influx.activities), 1)
        _, device = self.influx.activities[0]
        self.assertEqual(device, "3076f5f4187a")

    async def test_invalid_activity_is_rejected(self) -> None:
        with self.assertRaises(ValueError):
            self.pipeline.set_activity("", 0.5)
        with self.assertRaises(ValueError):
            self.pipeline.set_activity("walking", 1.5)

    async def test_error_counters(self) -> None:
        bad = bytearray(bytes.fromhex(golden.TEMPERATURE_HEX))
        bad[-1] ^= 0xFF
        self.pipeline.feed_bytes(bytes(bad) + bytes.fromhex(golden.STATUS_HEX))
        status = self.pipeline.status()
        self.assertEqual(status["link"]["crc_errors"], 1)
        self.assertEqual(status["link"]["malformed"], 0)
        self.assertEqual(status["link"]["counts"]["status"], 1)

    async def test_live_snapshot_and_freshness(self) -> None:
        before = self.pipeline.live()
        self.assertTrue(before["freshness"]["stale"])
        self.assertIsNone(before["temperature"]["c"])
        self.assertEqual(before["activity"]["classes"],
                         ["standing", "walking", "running"])
        self.assertEqual(before["activity"]["probs"]["walking"], 0.0)

        self.pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        after = self.pipeline.live()
        self.assertFalse(after["freshness"]["stale"])
        self.assertEqual(after["temperature"]["sensor"], "mlx90632")
        self.assertAlmostEqual(after["temperature"]["c"], 36.72, places=2)
        self.assertIn("temperature", after["freshness"]["streams"])

    async def test_bridge_takeover(self) -> None:
        first_reader, first_writer = await asyncio.open_connection(
            "127.0.0.1", self.pipeline.tcp_port
        )
        await self.wait_until(
            lambda: self.pipeline.status()["link"]["bridge_connections"] == 1
        )
        second_reader, second_writer = await asyncio.open_connection(
            "127.0.0.1", self.pipeline.tcp_port
        )
        await self.wait_until(
            lambda: self.pipeline.status()["link"]["takeovers"] == 1
        )
        status = self.pipeline.status()
        self.assertEqual(status["link"]["bridge_connections"], 2)
        self.assertEqual(status["link"]["state"], "connected")

        first_writer.close()
        second_writer.close()
        await first_writer.wait_closed()
        await second_writer.wait_closed()
        await self.wait_until(
            lambda: self.pipeline.status()["link"]["state"] == "disconnected"
        )


if __name__ == "__main__":
    unittest.main()
