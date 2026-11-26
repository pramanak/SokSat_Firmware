"""Tests for the DATA-03 REST endpoints (no WebSocket yet)."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

from fastapi.testclient import TestClient  # noqa: E402

from app.live import Settings  # noqa: E402
from app.main import create_app  # noqa: E402


class FakeWriter:
    def __init__(self) -> None:
        self.data = b""
        self.closed = False

    def write(self, data: bytes) -> None:
        self.data += data

    async def drain(self) -> None:
        return None

    def close(self) -> None:
        self.closed = True

    async def wait_closed(self) -> None:
        return None


class ApiTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        settings = Settings(
            tcp_host="127.0.0.1",
            tcp_port=0,
            sessions_dir=Path(self.tempdir.name),
            influx_url="",
            influx_token="",
        )
        self.app = create_app(settings)
        self.client = TestClient(self.app)
        self.client.__enter__()

    def tearDown(self) -> None:
        self.client.__exit__(None, None, None)
        self.tempdir.cleanup()

    def test_health(self) -> None:
        response = self.client.get("/api/health")
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.json()["status"], "ok")

    def test_status_is_provisional(self) -> None:
        response = self.client.get("/api/status")
        self.assertEqual(response.status_code, 200)
        body = response.json()
        self.assertEqual(body["contract"], "draft; UI schema pending")
        self.assertEqual(body["link"]["state"], "disconnected")
        self.assertEqual(body["activity"]["label"], "unknown")
        self.assertFalse(body["storage"]["influx"]["enabled"])

    def test_activity_endpoint(self) -> None:
        response = self.client.post(
            "/api/activity",
            json={
                "label": "walking",
                "confidence": 0.87,
                "probs": {"walking": 0.87},
                "metrics": {"windows": 3},
                "source": "ui",
            },
        )
        self.assertEqual(response.status_code, 200)
        body = response.json()["activity"]
        self.assertEqual(body["label"], "walking")
        self.assertEqual(body["source"], "ui")

        status = self.client.get("/api/status").json()
        self.assertEqual(status["activity"]["label"], "walking")
        self.assertEqual(status["activity"]["confidence"], 0.87)

    def test_activity_validation(self) -> None:
        response = self.client.post("/api/activity", json={"label": "", "confidence": 0.5})
        self.assertEqual(response.status_code, 422)
        response = self.client.post("/api/activity", json={"label": "walking", "confidence": 2})
        self.assertEqual(response.status_code, 422)

    def test_command_requires_bridge(self) -> None:
        response = self.client.post("/api/command", json={"command": "PRED:walking"})
        self.assertEqual(response.status_code, 409)

    def test_command_validation(self) -> None:
        response = self.client.post("/api/command", json={"command": "DROP TABLE"})
        self.assertEqual(response.status_code, 400)

    def test_command_with_fake_bridge(self) -> None:
        pipeline = self.client.app.state.pipeline
        writer = FakeWriter()
        pipeline.writer = writer
        response = self.client.post("/api/command", json={"command": "BEACON:5"})
        self.assertEqual(response.status_code, 200)
        self.assertEqual(writer.data, b"BEACON:5\n")


if __name__ == "__main__":
    unittest.main()
