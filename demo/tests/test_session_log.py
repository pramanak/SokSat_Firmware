"""Tests for the DATA-01 JSONL session logger."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from app import payload  # noqa: E402
from session_log import SessionLogger  # noqa: E402


class SessionLogTests(unittest.TestCase):
    def test_writes_one_json_line_per_frame(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            logger = SessionLogger(Path(temp_dir), "('127.0.0.1', 4242)")
            logger.open()
            self.assertIsNotNone(logger.path)
            logger.write(payload.decode_frame(bytes.fromhex(golden.TEMPERATURE_HEX)))
            logger.write(payload.decode_frame(bytes.fromhex(golden.STATUS_HEX)))
            logger.write_activity(
                {"label": "walking", "confidence": 0.9, "source": "ui"},
                device_id="3076f5f4187a",
            )
            logger.close()

            assert logger.path is not None
            lines = logger.path.read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(lines), 3)
            first = json.loads(lines[0])
            self.assertEqual(first["frame"]["header"]["type_name"], "temperature")
            self.assertAlmostEqual(first["frame"]["ambient_c"], 23.45, places=2)
            second = json.loads(lines[1])
            self.assertEqual(second["frame"]["header"]["type_name"], "status")
            self.assertTrue(second["frame"]["beacon_active"])
            third = json.loads(lines[2])
            self.assertEqual(third["type"], "activity")
            self.assertEqual(third["activity"]["label"], "walking")
            self.assertEqual(third["device_id"], "3076f5f4187a")

    def test_disabled_logger_is_a_noop(self) -> None:
        logger = SessionLogger(None, "peer")
        logger.open()
        logger.write(payload.decode_frame(bytes.fromhex(golden.TEMPERATURE_HEX)))
        logger.close()
        self.assertIsNone(logger.path)
        self.assertFalse(logger.enabled)


if __name__ == "__main__":
    unittest.main()
