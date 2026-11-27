"""Tests for the JSONL recording index and REST endpoints."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_payload as golden  # noqa: E402
from fastapi.testclient import TestClient  # noqa: E402

from app import payload  # noqa: E402
from app.live import Settings  # noqa: E402
from app.main import create_app  # noqa: E402
from app.sessions import SessionNameError, SessionStore  # noqa: E402


class SessionStoreTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        self.dir = Path(self.tempdir.name)
        self.path = self.dir / "session-1.jsonl"
        self.write_records(self.path)

    def tearDown(self) -> None:
        self.tempdir.cleanup()

    @staticmethod
    def write_records(path: Path) -> None:
        frame = payload.decode_frame(bytes.fromhex(golden.TEMPERATURE_HEX))
        records = [
            {"received_at": 1000.0, "frame": frame.as_dict()},
            {
                "received_at": 1001.0,
                "type": "activity",
                "device_id": "3076f5f4187a",
                "activity": {"label": "walking", "confidence": 0.9},
            },
        ]
        with path.open("w", encoding="utf-8") as handle:
            for record in records:
                handle.write(json.dumps(record) + "\n")

    def test_metadata(self) -> None:
        store = SessionStore(self.dir)
        sessions = store.list()
        self.assertEqual(len(sessions), 1)
        meta = sessions[0]
        self.assertEqual(meta["name"], "session-1.jsonl")
        self.assertEqual(meta["records"], 2)
        self.assertEqual(meta["frames"], 1)
        self.assertEqual(meta["activities"], 1)
        self.assertEqual(meta["kinds"], {"temperature": 1})
        self.assertEqual(meta["devices"]["3076f5fffef4187a"], 1)
        self.assertEqual(meta["started_at"], 1000.0)
        self.assertEqual(meta["ended_at"], 1001.0)
        self.assertEqual(meta["duration_s"], 1.0)
        self.assertFalse(meta["active"])

    def test_active_flag(self) -> None:
        store = SessionStore(self.dir)
        meta = store.get("session-1.jsonl", active=self.path)
        self.assertTrue(meta["active"])

    def test_cache_invalidates_on_append(self) -> None:
        store = SessionStore(self.dir)
        self.assertEqual(store.get("session-1.jsonl")["records"], 2)
        frame = payload.decode_frame(bytes.fromhex(golden.STATUS_HEX))
        with self.path.open("a", encoding="utf-8") as handle:
            handle.write(json.dumps({"received_at": 1002.0,
                                     "frame": frame.as_dict()}) + "\n")
        self.assertEqual(store.get("session-1.jsonl")["records"], 3)

    def test_records_filter_and_paging(self) -> None:
        store = SessionStore(self.dir)
        body = store.records("session-1.jsonl", kind="temperature")
        self.assertEqual(len(body["records"]), 1)
        self.assertEqual(body["records"][0]["frame"]["header"]["type_name"],
                         "temperature")
        activity = store.records("session-1.jsonl", kind="activity")
        self.assertEqual(len(activity["records"]), 1)
        paged = store.records("session-1.jsonl", offset=1, limit=1)
        self.assertEqual(len(paged["records"]), 1)
        self.assertEqual(paged["records"][0]["type"], "activity")

    def test_name_validation(self) -> None:
        store = SessionStore(self.dir)
        for name in ("../secret.jsonl", "notes.txt", "foo/bar.jsonl", "..jsonl"):
            with self.assertRaises(SessionNameError):
                store.get(name)


class SessionApiTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory()
        self.dir = Path(self.tempdir.name)
        self.path = self.dir / "session-1.jsonl"
        SessionStoreTests.write_records(self.path)
        settings = Settings(
            tcp_host="127.0.0.1",
            tcp_port=0,
            sessions_dir=self.dir,
            influx_url="",
            influx_token="",
        )
        self.app = create_app(settings)
        self.client = TestClient(self.app)
        self.client.__enter__()

    def tearDown(self) -> None:
        self.client.__exit__(None, None, None)
        self.tempdir.cleanup()

    def test_list_and_get(self) -> None:
        response = self.client.get("/api/sessions")
        self.assertEqual(response.status_code, 200)
        body = response.json()
        self.assertEqual(len(body["sessions"]), 1)
        self.assertEqual(body["sessions"][0]["name"], "session-1.jsonl")

        response = self.client.get("/api/sessions/session-1.jsonl")
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.json()["records"], 2)

        response = self.client.get("/api/sessions/missing.jsonl")
        self.assertEqual(response.status_code, 404)

    def test_active_session(self) -> None:
        self.client.app.state.pipeline.session = SimpleNamespace(
            path=self.path, close=lambda: None
        )
        body = self.client.get("/api/sessions").json()
        self.assertTrue(body["sessions"][0]["active"])

    def test_records_and_download(self) -> None:
        response = self.client.get("/api/sessions/session-1.jsonl/records",
                                   params={"kind": "temperature"})
        self.assertEqual(response.status_code, 200)
        self.assertEqual(len(response.json()["records"]), 1)

        response = self.client.get("/api/sessions/session-1.jsonl/download")
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.content, self.path.read_bytes())
        self.assertIn("application/x-ndjson", response.headers["content-type"])


if __name__ == "__main__":
    unittest.main()
