# Collar_Firmware

Soksat collar firmware (STM32WLE5, LoRaWAN Class A) plus the host-side tools
and tests used to validate it.

## Layout

```
Soksat_v1.1/          STM32CubeIDE project (application, LoRaWAN stack, tests build)
  Core/Src/           downlink.c, time_sync.c, power_state.c, data_packet.c, ...
  LoRaWAN/App/        lora_app.c (join, uplinks, downlink dispatch)
tools/
  decode_payload.py   typed frame decoder (temp, motion, activity, status)
  gateway_matching.py collar/weight-station correlation (FW-08)
tests/                host unit tests, run with tests/run_tests.sh
```

## Host tests

```
tests/run_tests.sh
```

Builds the C modules against the host and runs the parser, time-sync, power
state, payload encoder/decoder and gateway-matching suites.

## Gateway / server matching (FW-08)

The collar and the weight station are separate LoRaWAN nodes; the RAK7266S
gateway forwards both to the network server, which republishes each uplink on
`application/<app>/device/<DevEUI>/rx`. Identity therefore comes from the
DevEUI, so no device ID byte is added to the payload.

`tools/gateway_matching.py` subscribes to that topic, decodes the collar
telemetry, and pairs each weight-station frame with the collar frame that was
received at most `--window` seconds away (default 120 s, i.e. two collar
periods). Each station frame is correlated once, and the order of arrival
does not matter.

```
python3 tools/gateway_matching.py --mqtt 192.168.0.99 \
    --collar 0080e115069a42b6
```

Output is one JSON record per weighing:

```json
{"type": "soksat.correlation", "schema": 1, "paired": true,
 "timestamp": 1794549380, "delta_s": 33, "window_s": 120,
 "collar":  {"devEUI": "0080e115069a42b6", "fCnt": 37, "timestamp": 1794549347,
             "decoded": {"layout": "collar", "fields": {"temp_amb_c": 28.47}},
             "rx": {"snr": 13.0, "rssi": -30, "dr": 5, "frequency": 923200000}},
 "station": {"devEUI": "0080e115069a4301", "fCnt": 12, "timestamp": 1794549380,
             "decoded": {"layout": "collar", "fields": {"temp_amb_c": 30.82}},
             "rx": {"snr": 9.8, "rssi": -58, "dr": 4, "frequency": 924000000}}}
```

Options:

- `--emit-unpaired` also reports station frames that found no collar frame.
- `--station-decoder module:function` plugs in the weight station's own
  decoder (the firmware is owned by the weight-station team, so the default
  only tries the collar layout and otherwise keeps the raw bytes).
- `--stdin` replays captured traffic instead of connecting to the broker:

  ```
  mosquitto_sub -t 'application/soksat/device/+/rx' -v > uplinks.txt
  python3 tools/gateway_matching.py --stdin --collar 0080e115069a42b6 < uplinks.txt
  ```

- `--out-topic application/soksat/correlated` publishes the records back on
  the broker (needs `paho-mqtt`).

## Soak test and reliability report (FW-09)

Capture an hour of uplinks and let the report measure reliability from the
telemetry frame counter (a gap is a frame the network server never published;
command ACKs on fPort 3 are ignored):

```
mosquitto_sub -t 'application/soksat/device/+/rx' -v > soak.log   # 1 hour
python3 tools/soak_report.py soak.log --collar 0080e115069a42b6
```

```
device             0080e115069a42b6
frames             58 (expected 58, duplicates 0)
reliability        100.0 % (target 95.0 %)
interval (s)       mean 61.4 min 56 max 68
span               3520 s
datarate           {'5': 58}
snr (dB)           min 11.8 avg 13.4 max 14.6
```

The command exits non-zero when reliability is below `--min-reliability`
(95 % by default), so it can gate the Day 6 acceptance run.


## Payload formats

Four typed frames share fPort 2. Each carries a type byte and a Unix
timestamp, and is told apart by the type byte, not by length:

| Type | Frame | Size | Contents | Cadence |
|---|---|---|---|---|
| 1 | temp | 14 B | ambient/object temperature, battery | 30 min |
| 2 | motion | 9 + 12K, K ≤ 17 (≤213 B) | 17 IMU samples at 25 Hz | when full (~2.4 s) |
| 3 | activity | 14 B | head-down share, activity, steps, bouts, vibration | 15 min |
| 4 | status | 16 B | uptime, RSSI/SNR, samples dropped, tx retries, state, backlog | 60 min |

The motion frame carries `ax ay az gx gy gz` as int16 per row, plus a 40 ms
tick for the newest row. A full batch spans 680 ms and is 213 bytes, which is
~359 ms at SF7 — inside the dwell limit. The complete wire specification and
decode rules are in [`docs/payload.md`](docs/payload.md).

`tools/decode_payload.py` returns `layout: "temperature"`, `"motion"`,
`"activity"` or `"status"` with the values already scaled. Motion values are
always floats in **g** and **deg/s** (`ax_g`, `gx_dps`, …); missing readings
are `null`, never `NaN`. `--raw` adds the ADC counts. `--influx --dev-eui
<id>` prints Influx line protocol for measurement `lora_rx` with the
`dev_eui`/`type`/`gateway_id`/`data_rate` tags.

## Transmission scheduling

`tx_plan.c` schedules the three small frames on one radio: temperature every
30 min, activity every 15 min and status every hour. The IMU is sampled
continuously at 25 Hz, and a 213-byte motion frame leaves as soon as the
17-row ring is full — the MAC's RX windows cap the real rate at about one
packet every 2.4 s (~15 % duty, well over the legal 1 %). The plan keeps a
2.5 s guard between its own transmissions, a raised airtime budget, ±10 %
jitter without long-run drift, and a fixed priority order.
`MOTION_STREAM_TX = 0` restores the legal 40 s schedule (90 packets/h, 91 % of
the budget). Details and the simulated-day tests are in
[`docs/scheduling.md`](docs/scheduling.md).

## Downlink commands

Commands arrive on fPort 2 in the RX1/RX2 window of an uplink and are
answered on fPort 3 in the same wake cycle. `LED_BEACON` (`0x04`) flashes the
status LED N times (100 ms on / 150 ms off, 0 = 3, max 10) as soon as the
frame is parsed and repeats the burst for one minute, then stops. The frame
layout, opcode table and result codes are in
[`docs/downlink.md`](docs/downlink.md).

The LED also reports two states without a downlink: a failed join
double-blinks every 10 s, and the emergency power state shows a 5-flash burst
every 60 s. A beacon has priority over both and holds them off for its whole
one-minute campaign plus 1 s.

## AS923 notes

The deployment enforces the 400 ms uplink dwell time (network server
`UpDwellTime=1`), which caps the application payload at 11 bytes on DR2. The
small frames are 14–16 bytes, so the stack is configured with
`MIN_TX_DR_LIMIT_AS_923 = 3`: they use SF9 or better and a downlink that asks
for DR0..DR2 is rejected.

The 213-byte motion frame needs **DR5 (SF7)**: ~359 ms on air, the only
datarate under the 400 ms limit (SF8 would be ~600 ms, SF9 ~1.1 s). Low-power
and emergency modes keep the IMU off, so they only send the small frames and
can stay on DR3.

## Acceptance status

[`docs/acceptance.md`](docs/acceptance.md) maps the sprint's success criteria
and Definition of Done to the code, the host suites and the bench procedures
that close them — including the still-open power measurements and the 1-hour
soak.
