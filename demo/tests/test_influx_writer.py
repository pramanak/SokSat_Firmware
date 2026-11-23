"""Tests for the DATA-01 Influx line-protocol writer."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from app import payload  # noqa: E402
from influx_writer import InfluxWriter, frame_to_lines  # noqa: E402


def frame(hex_text: str):
    return payload.decode_frame(bytes.fromhex(hex_text))


class LineProtocolTests(unittest.TestCase):
    def test_imu_lines(self) -> None:
        decoded = frame(golden.IMU_HEX)
        lines = frame_to_lines(decoded)
        self.assertEqual(len(lines), 17)
        self.assertTrue(lines[0].startswith("human_demo_imu,device_id=3076f5f4187a "))
        self.assertIn("ax_g=0", lines[0])
        self.assertIn("az_g=1.175232", lines[0])
        self.assertIn("sequence=1234i", lines[0])
        self.assertIn("sample=0i", lines[0])
        self.assertTrue(lines[0].endswith(" 1795341599360"))
        self.assertTrue(lines[-1].endswith(" 1795341600000"))

    def test_temperature_line(self) -> None:
        decoded = frame(golden.TEMPERATURE_HEX)
        lines = frame_to_lines(decoded)
        self.assertEqual(len(lines), 1)
        line = lines[0]
        self.assertTrue(line.startswith("human_demo_temperature,device_id=3076f5f4187a "))
        self.assertIn("ambient_c=23.45", line)
        self.assertIn("object_c=36.72", line)
        self.assertIn("ambient_valid=true", line)
        self.assertIn("object_valid=true", line)
        self.assertIn("sequence=42i", line)

    def test_status_line(self) -> None:
        decoded = frame(golden.STATUS_HEX)
        lines = frame_to_lines(decoded)
        self.assertEqual(len(lines), 1)
        line = lines[0]
        self.assertTrue(line.startswith("human_demo_status,device_id=3076f5f4187a "))
        self.assertIn("led_state=2i", line)
        self.assertIn("beacon_active=true", line)
        self.assertIn("campaign_running=false", line)
        self.assertIn("battery_mv=4012i", line)
        self.assertIn("sequence=7i", line)


class WriterTests(unittest.TestCase):
    def test_batches_and_counts(self) -> None:
        sent: list[str] = []
        writer = InfluxWriter(
            "http://example", "token", "org", "bucket",
            batch_size=1000, sender=sent.append, start_thread=False,
        )
        writer.write_frame(frame(golden.IMU_HEX))
        writer.write_frame(frame(golden.TEMPERATURE_HEX))
        writer.write_frame(frame(golden.STATUS_HEX))
        self.assertEqual(writer.status()["buffered"], 19)
        self.assertEqual(writer.flush(), 19)
        self.assertEqual(len(sent), 1)
        self.assertEqual(len(sent[0].splitlines()), 19)
        self.assertEqual(writer.status()["points"], 19)
        self.assertEqual(writer.status()["errors"], 0)
        writer.close()

    def test_sender_error_is_counted(self) -> None:
        def fail(_payload: str) -> None:
            raise OSError("influx is down")

        writer = InfluxWriter(
            "http://example", "token", "org", "bucket",
            sender=fail, start_thread=False,
        )
        writer.write_frame(frame(golden.TEMPERATURE_HEX))
        self.assertEqual(writer.flush(), 0)
        status = writer.status()
        self.assertEqual(status["errors"], 1)
        self.assertIn("influx is down", status["last_error"])
        writer.close()

    def test_disabled_writer_is_a_noop(self) -> None:
        writer = InfluxWriter("", "", "", "", start_thread=False)
        writer.write_frame(frame(golden.TEMPERATURE_HEX))
        self.assertFalse(writer.status()["enabled"])
        self.assertEqual(writer.status()["buffered"], 0)
        writer.close()


if __name__ == "__main__":
    unittest.main()
