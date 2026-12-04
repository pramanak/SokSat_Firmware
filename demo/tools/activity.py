#!/usr/bin/env python3
"""Host-side activity estimator for the Human Demo collar.

Ported from the legacy pramanak/test pipeline (server/app/estimator.py): a
rule-based classifier over a 2 s IMU window, no training required. It follows
/ws/live for IMU frames, classifies standing / walking / running, and posts the
result to POST /api/activity. On label changes it can also send PRED:<label> so
the collar LED blinks in agreement.

The thresholds are the tuned values from that pipeline (accel in g, gyro in
deg/s). Run with --verbose to print the metrics while tuning a new collar.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import logging
import time
import urllib.request
from collections import Counter, deque

import numpy as np

DEFAULT_API = "http://127.0.0.1:8000"
DEFAULT_WS = "ws://127.0.0.1:8000/ws/live?kinds=imu"

SAMPLE_RATE_HZ = 25.0
WINDOW_S = 2.0
HOP_S = 0.5
SMOOTH_WINDOWS = 3

# Thresholds (legacy defaults, tuned on the original collar captures).
STILL_GYRO_MEAN = 8.0
STILL_ACCEL_STD = 0.03
STILL_SCATTER_DEG = 1.5
WALK_GYRO_MIN = 10.0
WALK_BAND_MIN = 0.30
WALK_AUTOC_MIN = 0.15
WALK_DOM_LO = 1.3
WALK_DOM_HI = 2.3
RUN_DOM_LO = 2.3
RUN_ACCEL_STD = 0.20
ENTER_STILL = 3
ENTER_MOTION = 2
HOLD_S = 6.0

# The MPU6050 has a noticeable zero-rate offset (this unit reads ~11 dps at
# rest). Learn it from windows that are still by accelerometer, then subtract
# it before judging stillness, the way the legacy calibration did.
BIAS_LEARN_ACCEL_STD = 0.06
BIAS_LEARN_SCATTER_DEG = 2.0
BIAS_FOLLOW = 0.1

UNKNOWN = "unknown"
VERDICT_LABEL = {"still": "standing", "walking": "walking", "running": "running"}
LABELS = ("standing", "walking", "running")
# The deployed firmware blinks once for "still"; newer builds also accept
# "standing". Sending "still" keeps the LED acknowledgement correct either way.
PRED_ALIAS = {"standing": "still"}

log = logging.getLogger("activity")


def _scatter(accel: np.ndarray) -> float:
    """Standard deviation of the gravity direction, in degrees."""
    mean_direction = accel.mean(axis=0)
    norm = float(np.linalg.norm(mean_direction))
    if norm < 1e-9:
        return 0.0
    directions = accel / np.maximum(np.linalg.norm(accel, axis=1, keepdims=True), 1e-9)
    angles = np.degrees(np.arccos(np.clip(directions @ (mean_direction / norm), -1.0, 1.0)))
    return float(angles.std())


def _periodicity(signal: np.ndarray, fs: float) -> tuple[float | None, float, float | None]:
    """Dominant frequency (0.5-5 Hz), band energy share and autocorrelation."""
    if len(signal) < 8:
        return None, 0.0, None
    centered = signal - signal.mean()
    if float(centered.std()) < 0.005:
        return None, 0.0, None
    windowed = centered * np.hanning(len(centered))
    power = np.abs(np.fft.rfft(windowed)) ** 2
    freqs = np.fft.rfftfreq(len(centered), 1.0 / fs)
    mask = (freqs >= 0.5) & (freqs <= 5.0)
    if not mask.any() or power[mask].sum() <= 0:
        return None, 0.0, None
    band_energy = float(power[mask].sum() / max(power[1:].sum(), 1e-12))
    dominant = float(freqs[mask][int(np.argmax(power[mask]))])
    autocorr = None
    lag = int(round(fs / dominant)) if dominant > 0 else 0
    if 2 <= lag < len(centered) // 2:
        denom = float((centered * centered).sum())
        if denom > 0:
            autocorr = float((centered[:-lag] * centered[lag:]).sum() / denom)
    return dominant, band_energy, autocorr


class ActivityEstimator:
    """Streaming rule-based classifier over 2 s IMU windows."""

    def __init__(self, fs: float = SAMPLE_RATE_HZ, window_s: float = WINDOW_S,
                 hop_s: float = HOP_S) -> None:
        self.fs = float(fs)
        self.window = deque(maxlen=max(2, round(window_s * self.fs)))
        self.hop = max(1, round(hop_s * self.fs))
        self.since = 0
        self.state = UNKNOWN
        self.candidate: str | None = None
        self.candidate_count = 0
        self.stable_at = time.monotonic()
        self.confidence = 0.0
        self.history: deque[str] = deque(maxlen=max(1, SMOOTH_WINDOWS))
        self.metrics: dict = {}
        self.windows = 0
        self.bias = np.zeros(3, dtype=np.float64)
        self.bias_ready = False

    def reset(self) -> None:
        self.window.clear()
        self.since = 0
        self.state = UNKNOWN
        self.candidate = None
        self.candidate_count = 0
        self.stable_at = time.monotonic()
        self.confidence = 0.0
        self.history.clear()
        self.metrics = {}
        self.windows = 0

    @property
    def label(self) -> str:
        return VERDICT_LABEL.get(self.state, UNKNOWN)

    def update(self, rows) -> dict | None:
        """Feed IMU rows (dicts with ax_g .. gz_dps); returns a result when the
        window and hop are satisfied, otherwise None."""
        for row in rows:
            self.window.append(
                (
                    float(row["ax_g"]),
                    float(row["ay_g"]),
                    float(row["az_g"]),
                    float(row["gx_dps"]),
                    float(row["gy_dps"]),
                    float(row["gz_dps"]),
                )
            )
        self.since += len(rows)
        if len(self.window) < self.window.maxlen or self.since < self.hop:
            return None
        self.since = 0
        return self._predict()

    def _predict(self) -> dict:
        data = np.asarray(self.window, dtype=np.float64)
        accel = data[:, :3]
        gyro = data[:, 3:]
        accel_mag = np.linalg.norm(accel, axis=1)
        gyro_mag = np.linalg.norm(gyro, axis=1)
        accel_std = float(accel_mag.std())
        gyro_std = float(gyro_mag.std())
        scatter = _scatter(accel)
        if accel_std < BIAS_LEARN_ACCEL_STD and scatter < BIAS_LEARN_SCATTER_DEG:
            mean_gyro = gyro.mean(axis=0)
            if not self.bias_ready:
                self.bias = mean_gyro
                self.bias_ready = True
            else:
                self.bias += BIAS_FOLLOW * (mean_gyro - self.bias)
        gyro_mean = float(np.linalg.norm(gyro - self.bias, axis=1).mean())
        dominant, band_energy, autocorr = _periodicity(accel_mag, self.fs)

        verdict, strength = self._verdict(
            accel_std, gyro_mean, scatter, dominant, band_energy, autocorr
        )
        self._advance(verdict, strength)
        self.history.append(verdict)

        votes: Counter[str] = Counter()
        for verdict_name in self.history:
            mapped = VERDICT_LABEL.get(verdict_name)
            if mapped:
                votes[mapped] += 1
        total = sum(votes.values())
        probs = {label: (votes[label] / total if total else 0.0) for label in LABELS}

        self.windows += 1
        self.metrics = {
            "accel_std_g": round(accel_std, 4),
            "gyro_mean_dps": round(gyro_mean, 2),
            "gyro_std_dps": round(gyro_std, 2),
            "gyro_bias_dps": round(float(np.linalg.norm(self.bias)), 2),
            "gravity_scatter_deg": round(scatter, 2),
            "dominant_hz": None if dominant is None else round(dominant, 2),
            "band_energy": round(band_energy, 3),
            "autocorr": None if autocorr is None else round(autocorr, 3),
        }
        return {
            "label": self.label,
            "confidence": round(self.confidence, 4),
            "probs": {name: round(value, 4) for name, value in probs.items()},
            "metrics": dict(self.metrics),
            "verdict": verdict,
        }

    def _verdict(self, accel_std: float, gyro_mean: float, scatter: float,
                 dominant_hz: float | None, band_energy: float,
                 autocorr: float | None) -> tuple[str, float]:
        still = (
            gyro_mean < STILL_GYRO_MEAN
            and accel_std < STILL_ACCEL_STD
            and scatter < STILL_SCATTER_DEG
        )
        if still:
            margin = 1.0 - max(
                gyro_mean / STILL_GYRO_MEAN,
                accel_std / STILL_ACCEL_STD,
                scatter / STILL_SCATTER_DEG,
            )
            return "still", max(0.5, 0.7 + 0.3 * margin)

        if (
            dominant_hz is not None
            and dominant_hz >= RUN_DOM_LO
            and accel_std >= RUN_ACCEL_STD
        ):
            return "running", min(1.0, 0.6 + accel_std)

        if (
            dominant_hz is not None
            and WALK_DOM_LO <= dominant_hz <= WALK_DOM_HI
            and band_energy >= WALK_BAND_MIN
            and (autocorr or 0.0) >= WALK_AUTOC_MIN
            and gyro_mean >= WALK_GYRO_MIN
        ):
            reliability = min(1.0, band_energy + (autocorr or 0.0))
            return "walking", min(1.0, 0.6 + 0.4 * reliability)

        return UNKNOWN, 0.3

    def _advance(self, verdict: str, strength: float) -> None:
        now = time.monotonic()
        if verdict == self.state:
            self.candidate = None
            self.candidate_count = 0
            self.stable_at = now
            self.confidence = strength
            return
        if verdict != UNKNOWN:
            if self.candidate == verdict:
                self.candidate_count += 1
            else:
                self.candidate = verdict
                self.candidate_count = 1
            required = ENTER_STILL if verdict == "still" else ENTER_MOTION
            if self.candidate_count >= required:
                self.state = verdict
                self.candidate = None
                self.candidate_count = 0
                self.stable_at = now
                self.confidence = strength
            return
        if now - self.stable_at > HOLD_S and self.state != UNKNOWN:
            self.state = UNKNOWN
            self.stable_at = now
            self.confidence = 0.3


def _post_json(url: str, payload: dict) -> dict:
    request = urllib.request.Request(
        url,
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=5.0) as response:
        return json.loads(response.read())


def publish(api: str, result: dict, source: str = "estimator") -> None:
    _post_json(
        f"{api}/api/activity",
        {
            "label": result["label"],
            "confidence": result["confidence"],
            "probs": result["probs"],
            "metrics": result["metrics"],
            "source": source,
        },
    )


def send_prediction(api: str, label: str) -> None:
    command = PRED_ALIAS.get(label, label)
    _post_json(f"{api}/api/command", {"command": f"PRED:{command}"})


async def run(args: argparse.Namespace) -> int:
    try:
        import websockets
    except ImportError as exc:  # pragma: no cover - dependency hint
        log.error("websockets is not installed: %s", exc)
        return 2

    estimator = ActivityEstimator()
    last_tick: int | None = None
    last_label: str | None = None
    last_post = 0.0
    last_pred = 0.0
    while True:
        try:
            async with websockets.connect(args.ws, ping_interval=20) as socket:
                log.info("connected to %s", args.ws)
                async for message in socket:
                    try:
                        event = json.loads(message)
                    except json.JSONDecodeError:
                        continue
                    if event.get("kind") != "imu":
                        continue
                    frame = event.get("frame") or {}
                    rows = frame.get("rows") or []
                    if not rows:
                        continue
                    tick = frame.get("tick")
                    if last_tick is not None and tick is not None:
                        new_samples = tick - last_tick
                        if new_samples <= 0 or new_samples > len(rows) + 2:
                            log.info("IMU gap of %s samples, resetting window", new_samples)
                            estimator.reset()
                    if tick is not None:
                        last_tick = tick

                    result = estimator.update(rows)
                    if result is None:
                        continue
                    if args.verbose:
                        log.info(
                            "%-8s %.2f  %s",
                            result["label"],
                            result["confidence"],
                            result["metrics"],
                        )
                    now = time.monotonic()
                    changed = result["label"] != last_label
                    if not args.dry_run and (changed or now - last_post >= args.interval):
                        await asyncio.to_thread(publish, args.api, result)
                        last_post = now
                    if changed and last_label is not None and args.led:
                        if (
                            result["label"] in LABELS
                            and not args.dry_run
                            and now - last_pred >= 3.0
                        ):
                            await asyncio.to_thread(send_prediction, args.api, result["label"])
                            last_pred = now
                    last_label = result["label"]
        except asyncio.CancelledError:
            raise
        except Exception as exc:  # noqa: BLE001 - reconnect on any link error
            log.warning("stream error: %s (retrying)", exc)
            await asyncio.sleep(max(1.0, args.reconnect))


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Collar activity estimator")
    parser.add_argument("--api", default=DEFAULT_API)
    parser.add_argument("--ws", default=DEFAULT_WS)
    parser.add_argument(
        "--interval",
        type=float,
        default=2.0,
        help="seconds between keepalive POSTs (label changes post immediately)",
    )
    parser.add_argument("--led", action="store_true", help="send PRED:<label> on changes")
    parser.add_argument("--dry-run", action="store_true", help="print only, never POST")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--reconnect", type=float, default=2.0)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(levelname)s %(message)s",
    )
    try:
        return asyncio.run(run(args))
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
