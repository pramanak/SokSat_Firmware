"""Tests for the DATA-03 REST, live and WebSocket endpoints."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from fastapi.testclient import TestClient  # noqa: E402

from app import payload  # noqa: E402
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

    def test_status_contract(self) -> None:
        response = self.client.get("/api/status")
        self.assertEqual(response.status_code, 200)
        body = response.json()
        self.assertEqual(body["contract"], "1.0")
        self.assertEqual(body["link"]["state"], "disconnected")
        self.assertEqual(body["activity"]["label"], "unknown")
        self.assertFalse(body["storage"]["influx"]["enabled"])
        self.assertIn("freshness", body)
        self.assertIn("ws", body)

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
        for command in ("DROP TABLE", "TAREX", "PRED:", "TIME:", "SCALE:"):
            response = self.client.post("/api/command", json={"command": command})
            self.assertEqual(response.status_code, 400, command)

    def test_command_tare_is_exact(self) -> None:
        pipeline = self.client.app.state.pipeline
        writer = FakeWriter()
        pipeline.writer = writer
        response = self.client.post("/api/command", json={"command": "TARE"})
        self.assertEqual(response.status_code, 200)
        self.assertEqual(writer.data, b"TARE\n")

    def test_command_with_fake_bridge(self) -> None:
        pipeline = self.client.app.state.pipeline
        writer = FakeWriter()
        pipeline.writer = writer
        response = self.client.post("/api/command", json={"command": "BEACON:5"})
        self.assertEqual(response.status_code, 200)
        self.assertEqual(writer.data, b"BEACON:5\n")

    def test_web_dashboard(self) -> None:
        response = self.client.get("/")
        self.assertEqual(response.status_code, 200)
        self.assertIn("សុខសត្វ", response.text)
        self.assertIn("សកម្មភាព", response.text)

        css = self.client.get("/styles.css")
        self.assertEqual(css.status_code, 200)
        self.assertIn("--navy", css.text)

        script = self.client.get("/app.js")
        self.assertEqual(script.status_code, 200)
        self.assertIn("/ws/live", script.text)

    def test_live_snapshot(self) -> None:
        pipeline = self.client.app.state.pipeline
        body = self.client.get("/api/live").json()
        self.assertEqual(body["contract"], "1.0")
        self.assertTrue(body["freshness"]["stale"])
        self.assertEqual(body["activity"]["classes"], ["standing", "walking", "running"])
        self.assertEqual(body["activity"]["probs"]["walking"], 0.0)

        pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
        body = self.client.get("/api/live").json()
        self.assertEqual(body["temperature"]["sensor"], "mlx90632")
        self.assertAlmostEqual(body["temperature"]["c"], 36.72, places=2)
        self.assertFalse(body["freshness"]["stale"])

        ntc = payload.encode_temperature(
            "30:76:F5:F4:18:7A", 43, 1795341600000, 200000, 23.45, None
        )
        pipeline.feed_bytes(ntc)
        body = self.client.get("/api/live").json()
        self.assertEqual(body["temperature"]["sensor"], "ntc")
        self.assertAlmostEqual(body["temperature"]["c"], 23.45, places=2)

        pipeline.feed_bytes(bytes.fromhex(golden.IMU_HEX))
        body = self.client.get("/api/live").json()
        imu = payload.decode_frame(bytes.fromhex(golden.IMU_HEX))
        self.assertAlmostEqual(
            body["motion"]["az_ms2"],
            imu.rows[-1].az_g * 9.80665,
            places=5,
        )

        pipeline.feed_bytes(bytes.fromhex(golden.WEIGHT_HEX))
        body = self.client.get("/api/live").json()
        self.assertAlmostEqual(body["weight"]["weight_kg"], 48.75, places=3)

    def test_websocket_stream(self) -> None:
        pipeline = self.client.app.state.pipeline
        with self.client.websocket_connect("/ws/live") as ws:
            hello = ws.receive_json()
            self.assertEqual(hello["type"], "hello")
            self.assertEqual(hello["contract"], "1.0")
            self.assertEqual(hello["status"]["contract"], "1.0")

            pipeline.feed_bytes(bytes.fromhex(golden.TEMPERATURE_HEX))
            event = ws.receive_json()
            self.assertEqual(event["type"], "frame")
            self.assertEqual(event["kind"], "temperature")
            self.assertEqual(event["frame"]["sensor"], "mlx90632")

            response = self.client.post(
                "/api/activity",
                json={"label": "walking", "confidence": 0.9,
                      "probs": {"walking": 0.9}},
            )
            self.assertEqual(response.status_code, 200)
            event = ws.receive_json()
            self.assertEqual(event["type"], "activity")
            self.assertEqual(event["activity"]["label"], "walking")

            ws.send_json({"type": "ping"})
            pong = ws.receive_json()
            self.assertEqual(pong["type"], "pong")

    def test_websocket_replay_and_filter(self) -> None:
        pipeline = self.client.app.state.pipeline
        with self.client.websocket_connect("/ws/live") as ws:
            self.assertEqual(ws.receive_json()["type"], "hello")
            pipeline.feed_bytes(
                bytes.fromhex(golden.STATUS_HEX) + bytes.fromhex(golden.IMU_HEX)
            )
            self.assertEqual(ws.receive_json()["kind"], "status")
            self.assertEqual(ws.receive_json()["kind"], "imu")

        with self.client.websocket_connect("/ws/live?kinds=imu&replay=10") as ws:
            hello = ws.receive_json()
            self.assertGreaterEqual(hello["history"]["count"], 1)
            event = ws.receive_json()
            self.assertEqual(event["type"], "frame")
            self.assertEqual(event["kind"], "imu")


if __name__ == "__main__":
    unittest.main()
