# Activity classification

The collar streams raw IMU frames; it does not classify on-device. The API is a
sink for activity results (`POST /api/activity`), and the host-side estimator in
`tools/activity.py` is the producer that feeds it.

The estimator is a rule-based port of the legacy `pramanak/test` pipeline
(`server/app/estimator.py`), which was tuned on the original collar captures.
No model training is required.

## Run

```powershell
# keep the dashboard label + LED in sync with the prediction
.\demo\scripts\activity.ps1 -Led

# print the features while tuning a new collar
.\demo\scripts\activity.ps1 -Led -Verbose
```

```bash
./demo/scripts/activity.sh --led
```

It follows `ws://127.0.0.1:8000/ws/live?kinds=imu`, classifies over a 2 s window
with a 0.5 s hop, and posts `POST /api/activity` on every label change plus a
2 s keepalive. `--dry-run` prints predictions without posting.

With `--led`, every label change also sends `PRED:<label>` on
`POST /api/command`; the collar LED blinks once for standing, three times for
walking and four times for running. Standing is sent as `PRED:still` because
that is what the deployed firmware maps to one blink; newer firmware also
accepts `standing`.

## Labels

| Estimator verdict | Published label | UI class |
|---|---|---|
| `still` | `standing` | standing |
| `walking` | `walking` | walking |
| `running` | `running` | running |
| `unknown` (held 6 s) | `unknown` | unknown |

Sitting and standing are both `still`: the demo UI has three classes and the
collar's tilt cannot separate them reliably. The legacy captures keep both for
a future four-class model.

## Features and thresholds

Accel is in g, gyro in deg/s. A 2 s window at 25 Hz is 50 samples.

| Verdict | Rule |
|---|---|
| still | gyro mean < 8 dps **and** accel std < 0.03 g **and** gravity scatter < 1.5° |
| running | dominant frequency ≥ 2.3 Hz **and** accel std ≥ 0.20 g |
| walking | dominant 1.3–2.3 Hz **and** band energy ≥ 0.30 **and** autocorrelation ≥ 0.15 **and** gyro mean ≥ 10 dps |

Dominant frequency, band energy and autocorrelation come from the FFT of the
accel magnitude over 0.5–5 Hz. Transitions are debounced: 3 windows to enter
`still`, 2 to enter motion, and a 6 s silence before falling back to `unknown`.

The constants are at the top of `tools/activity.py`; `--verbose` prints
`accel_std_g`, `gyro_mean_dps`, `gyro_bias_dps`, `gravity_scatter_deg`,
`dominant_hz`, `band_energy` and `autocorr` for every window.

### Gyro bias

The MPU6050 has a noticeable zero-rate offset (the demo unit reads ~11 dps at
rest). Windows that are still by accelerometer (`accel_std < 0.06 g`,
`scatter < 2°`) learn that offset, which is then subtracted from the gyro
magnitude before judging stillness — the same idea as the legacy calibration
file. The learned value is reported as `gyro_bias_dps`.

## Validation

`tests/test_activity.py` replays the three labeled captures from the legacy
pipeline (`tests/data/activity/{sitting,standing,walking}.npz`, 45 s each at
50 Hz, raw LSB) and asserts:

- sitting and standing → `standing`
- walking (1.53 Hz cadence) → `walking`
- a standing → walking transition debounces and ends on `walking`

## What it writes

Each POST is stored by the API in memory, written to InfluxDB
(`human_demo_activity`) and the active JSONL session, and broadcast on the
WebSocket, so the dashboard activity card updates immediately.
