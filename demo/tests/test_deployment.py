"""Assertions for the isolated DATA-01 compose environment."""

from __future__ import annotations

import unittest
from pathlib import Path

DEMO = Path(__file__).resolve().parents[1]
COMPOSE = (DEMO / "docker-compose.yml").read_text(encoding="utf-8")
ENV = (DEMO / ".env.demo").read_text(encoding="utf-8")


class DeploymentTests(unittest.TestCase):
    def test_project_and_resource_names(self) -> None:
        self.assertIn("name: human-demo", COMPOSE)
        for name in (
            "human-demo-net",
            "human-demo-influx-data",
            "human-demo-influx-config",
            "human-demo-sessions",
            "human-demo-influxdb",
            "human-demo-api",
        ):
            self.assertIn(name, COMPOSE)

    def test_services_and_images(self) -> None:
        self.assertIn("image: influxdb:2.7", COMPOSE)
        self.assertIn("image: human-demo-api:0.1.0", COMPOSE)
        self.assertIn("docker/api.Dockerfile", COMPOSE)
        self.assertIn("condition: service_healthy", COMPOSE)
        self.assertNotIn("human-demo-ingest", COMPOSE)

    def test_ports_are_demo_only(self) -> None:
        for token in (
            "HUMAN_DEMO_API_PORT",
            "HUMAN_DEMO_TCP_PORT",
            "HUMAN_DEMO_INFLUX_PORT",
            "18086",
        ):
            self.assertIn(token, COMPOSE)
        self.assertNotIn("0.0.0.0:", COMPOSE)

    def test_healthchecks(self) -> None:
        self.assertIn("influx", COMPOSE)
        self.assertIn("ping", COMPOSE)
        self.assertIn("/api/health", COMPOSE)

    def test_no_cattle_references(self) -> None:
        lowered = COMPOSE.lower()
        for forbidden in ("cattle", "production", "mqtt", "lora", "gateway"):
            self.assertNotIn(forbidden, lowered)

    def test_demo_credentials(self) -> None:
        self.assertIn("INFLUX_ORG=human-demo", ENV)
        self.assertIn("INFLUX_BUCKET=human-demo", ENV)
        self.assertIn("INFLUX_TOKEN=human-demo-token", ENV)
        self.assertIn("INFLUX_PASSWORD=human-demo-password", ENV)
        self.assertIn("HUMAN_DEMO_API_PORT=8000", ENV)
        self.assertIn("HUMAN_DEMO_TCP_PORT=9000", ENV)


if __name__ == "__main__":
    unittest.main()
