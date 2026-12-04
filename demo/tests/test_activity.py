"""Tests for the host-side activity estimator against the legacy captures."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from activity import ActivityEstimator, LABELS  # noqa: E402

CAPTURES = ROOT / "tests" / "data" / "activity"

ACCEL_LSB_PER_G = 4096.0
GYRO_LSB_PER_DPS = 65.5


def load_capture(name: str) -> tuple[list[dict], float]:
    """Rows in the frame units (g, deg/s) plus the capture sample rate."""
    samples = np.load(CAPTURES / f"{name}.npz")["samples"]
    fs = 1.0 / float(np.median(np.diff(samples[:, 0])))
    rows = [
        {
            "ax_g": row[1] / ACCEL_LSB_PER_G,
            "ay_g": row[2] / ACCEL_LSB_PER_G,
            "az_g": row[3] / ACCEL_LSB_PER_G,
            "gx_dps": row[4] / GYRO_LSB_PER_DPS,
            "gy_dps": row[5] / GYRO_LSB_PER_DPS,
            "gz_dps": row[6] / GYRO_LSB_PER_DPS,
        }
        for row in samples
    ]
    return rows, fs


class CaptureTests(unittest.TestCase):
    def labels_for(self, name: str, batch: int = 17) -> list[str]:
        rows, fs = load_capture(name)
        estimator = ActivityEstimator(fs=fs)
        labels: list[str] = []
        for start in range(0, len(rows), batch):
            result = estimator.update(rows[start : start + batch])
            if result is not None:
                labels.append(result["label"])
        return labels

    def test_standing_capture_is_standing(self) -> None:
        labels = self.labels_for("standing")
        self.assertGreater(len(labels), 10)
        settled = labels[len(labels) // 4 :]
        self.assertEqual(set(settled), {"standing"})

    def test_sitting_capture_is_standing(self) -> None:
        labels = self.labels_for("sitting")
        self.assertGreater(len(labels), 10)
        settled = labels[len(labels) // 4 :]
        self.assertEqual(set(settled), {"standing"})

    def test_walking_capture_is_walking(self) -> None:
        labels = self.labels_for("walking")
        self.assertGreater(len(labels), 10)
        settled = labels[len(labels) // 4 :]
        self.assertEqual(set(settled), {"walking"})

    def test_labels_stay_inside_the_ui_set(self) -> None:
        for name in ("sitting", "standing", "walking"):
            for label in self.labels_for(name):
                self.assertIn(label, LABELS + ("unknown",))


class TransitionTests(unittest.TestCase):
    def test_walk_after_standing_switches_and_debounces(self) -> None:
        standing, fs = load_capture("standing")
        walking, _ = load_capture("walking")
        estimator = ActivityEstimator(fs=fs)

        labels: list[str] = []
        for rows in (standing, walking):
            for start in range(0, len(rows), 17):
                result = estimator.update(rows[start : start + 17])
                if result is not None:
                    labels.append(result["label"])

        self.assertGreater(len(labels), 20)
        self.assertEqual(labels[-1], "walking")
        # The switch must not happen before the walking section feeds the
        # estimator: after the initial debounce the standing run stays standing.
        self.assertEqual(set(labels[3 : len(labels) // 4]), {"standing"})

    def test_gap_reset_clears_the_window(self) -> None:
        rows, fs = load_capture("standing")
        estimator = ActivityEstimator(fs=fs)
        for start in range(0, 200, 17):
            estimator.update(rows[start : start + 17])
        self.assertGreater(len(estimator.window), 0)
        estimator.reset()
        self.assertEqual(len(estimator.window), 0)
        self.assertEqual(estimator.label, "unknown")


if __name__ == "__main__":
    unittest.main()
