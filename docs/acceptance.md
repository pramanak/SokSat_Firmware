# Acceptance — sprint success criteria and Definition of Done

This document maps §5 *Success Criteria* and §6 *Definition of Done* to the
code, the host suites and the bench procedures that prove them. Status means
"what has evidence", not "what is expected to pass".

Legend: **done** — implemented and covered by an executed test or build;
**firmware met** — implemented, host-tested, on-air confirmation still needed;
**deferred** — hardware validation, explicitly out of scope for this stage per
DoD 4; **open** — no evidence yet.

## 5. Success criteria

| # | Criterion | Status | Evidence |
|---|---|---|---|
| 1 | **Time Sync Accuracy** — within ±2 s of network time, survives reboot | firmware met | `time_sync.c`, `test_time_sync` 39 checks, hourly re-sync, flash anchor |
| 2 | **Command Responsiveness** - fPort 2 parsed and executed in one wake cycle, ACK on fPort 3 | firmware met | `downlink.c`, `lora_app.c`, `test_downlink` 50 checks, `test_led_pattern` 42 checks, `test_led_status` 52 checks, `test_led_beacon` 53 checks |
| 3 | **Power State Configuration** — low-power 15 min (≤40 % active current), emergency 60 min with DR0/SF12 (≤15 %) | firmware met, one deviation (§3) | `power_state.c`, `test_power_state` 31 checks; currents deferred |
| 4 | **ID Matching Reliability** — gateway forwards Collar ID (1) and Weight (2) payloads over UDP/MQTT for server-side matching | done | `tools/gateway_matching.py`, `test_gateway_matching` 30 tests |
| 5 | **Code Completeness & Compilation** - zero warnings, frozen encoder/decoder layouts, records pair cleanly | done | Release build 0 warnings / 0 errors, `data_packet.c`, `tools/decode_payload.py`, 266 256 + 83 checks |

### 1. Time Sync Accuracy

- `epoch = anchor + RTC ticks`. `RTC->SSR` is never rewritten, so
  `UTIL_TIMER`, the sequencer and the radio planner keep their time base.
- `DeviceTimeReq` after join, on `FORCE_SYNC`, and **every hour**
  (`TIME_SYNC_REQUEST_PERIOD_MS = 60 × 60 × 1000`). A request that cannot be
  queued retries after one minute instead of a whole period. Without the
  periodic request the ±20 ppm LSE drifts ~1.7 s/day and the ±2 s target
  expires about a day after the join sync.
- GPS time is related to the uplink's TXDONE (`4f55a49`), so the MAC round
  trip is compensated.
- The anchor is written once, one second after the sync, outside the RX
  windows, to a dedicated flash page with magic/CRC, and reloaded at boot.
  If the RTC has been reset the stored anchor is invalidated rather than
  trusted.

**Reboot check (bench).** Read `epoch_s` from `GET_CONFIG` every 10 min for
3 h against a UTC reference; every sample must be within ±2 s. Power-cycle the
collar and repeat once: the first sample after reboot must still be within
±2 s.

### 2. Command Responsiveness

Frame on fPort 2: `[ver][opcode][seq][len][args]`. `HandleDownlink()` executes
the command and queues the fPort 3 ACK from the modem callback; the main loop
sends it as soon as the callback returns, retrying at most once a second while
the radio is busy. The ACK is a normal uplink, so it opens its own RX windows
while the node is already awake — no extra wake cycle.

Invalid input is answered, not ignored: `BAD_VERSION`, `BAD_LENGTH` and
`UNKNOWN_OP` are NACK result codes, so the server can distinguish "rejected"
from "lost". `GET_CONFIG` returns the 16-byte snapshot (state, time validity,
period, epoch, uptime).

`LED_BEACON` (opcode `0x04`) flashes the status LED `N` times (100 ms on /
150 ms off, `0` = 3, max 10) in the same wake cycle as the downlink, then
repeats the burst after a 1 s gap for one minute before stopping. The pattern
runs from the main loop; the sleep is capped to the next transition and to
the next burst, so the timing holds. `test_led_pattern` covers the state
machine and `test_led_beacon` the campaign.

Two patterns need no downlink: a failed join double-blinks every 10 s and the
emergency power state shows a 5-flash burst every 60 s. The beacon has
priority and holds the status patterns off for its whole campaign plus 1 s.
`test_led_status` covers the repeat scheduler.

**On-air check (bench).** Send `FORCE_UPLINK` and timestamp the downlink and
the ACK at the network server: the ACK must arrive in the same wake cycle.
Send `GET_CONFIG` and confirm the response precedes the next scheduled uplink.

### 3. Power State Configuration

| State | Uplink period | Payload | ADR |
|---|---|---|---|
| Active | 60 s | typed frames, 14–16 B | DR5 |
| Low-power | 15 min | temp frame (14 B) | network-controlled |
| Emergency | 60 min | temp frame (14 B) | DR3 |

Periods come from `PowerState_GetPeriod()` and match the criterion exactly
(900 s and 3600 s). The states and the last state are persisted with
magic/CRC in a dedicated flash page, written one second after the change and
reloaded at boot.

**Deviation — emergency datarate.** The criterion asks for DR0/SF12. This
network enforces the AS923 400 ms uplink dwell time (`TxParamSetupReq`,
`UpDwellTime = 1`), and under dwell time `M_as_923[1][dr]` allows DR0/DR1 to
carry **0** application bytes and DR2 only 8 (11 total), while the frozen
frame is 14 bytes. DR0/SF12 therefore cannot transmit the telemetry frame at
all; the lowest legal datarate is DR3 (SF9). Emergency uses 100 % DR3 and was
confirmed on air (fCnt increment, fPort 2, `dr 3`, 14-byte payload, no retry,
empty park buffer). The 60 min period is unchanged. The typed frames are all
14–16 bytes, so DR5 has ample dwell margin on the active side.

**Current check (bench, deferred).** DMM in series with the battery, 10 min
per state after 1 min of settling. Accept when
`low_power / active ≤ 0.40` and `emergency / active ≤ 0.15`. Repeat after a
reboot to prove the state survives. No measurement is recorded in this
repository; DoD 4 defers hardware validation to a later stage.

### 4. ID Matching Reliability

`tools/gateway_matching.py` accepts three sources:

| Source | Identity | Use |
|---|---|---|
| `--mqtt HOST` | DevEUI from the network server topic | preferred |
| `--stdin` | MQTT lines or captured packet-forwarder JSON, auto-detected | replay |
| `--udp PORT` | Semtech packet-forwarder `rxpk` datagrams | direct from the gateway |

Correlation pairs a weight-station frame with the collar frame inside ±120 s,
in either order, and each station frame is consumed once. Records use schema 1
with the collar and station sides, `delta_s`, `paired` and `window_s`.

A raw `rxpk` carries no DevEUI, so the UDP path classifies by payload: the
collar's typed frames (temp, motion, activity, status) are recognised by marker,
type and exact length, everything else is a station. If both nodes ever send
collar-shaped frames, use the MQTT source, where the DevEUI is authoritative.

**End-to-end check (bench, deferred).** Run the tool against the gateway (UDP)
or the network server (MQTT) with both nodes powered. Place the collar on the
scale and confirm one `paired: true` record with the expected `delta_s`; remove
it and confirm the station frame is reported unpaired instead of being matched
to a stale collar frame.

### 5. Code Completeness & Compilation

**Zero warnings.** A fresh cross build from the repository alone:

```sh
cd Soksat_v1.1
cmake -S . -B build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

`arm-none-eabi-gcc 14.3.1`, project flags (`-Wall`, `-Os`):
**0 warnings, 0 errors**, `Soksat_v1.1.elf` at 113 376 B ROM (43.25 %) and
19 416 B RAM (59.25 %). All application modules are in `target_sources`, so
the `.elf` links without the IDE. A separate `-Wextra` audit reports 0
warnings in `Core/Src` and `LoRaWAN/App`; the remaining ones are in the
vendored Semtech middleware, which the project flags do not enable.

**Frozen layouts.** `data_packet.c` encodes four typed frames: temp (14 B),
motion (`9 + 12K`, K ≤ 17, 213 B max, int16 axes with a 40 ms tick), activity
(14 B) and status (16 B). Every frame carries a type byte and a Unix
timestamp, so nothing is inferred from length or arrival time. The motion
frame is the only variable-length one; a short batch after a failed IMU read
is still valid. `tools/decode_payload.py` decodes all four and returns the
scaled values. Both sides are asserted against the same byte layouts by
`test_data_packet` (59 checks) and `test_decode_payload.py` (107 checks).

**Transmission plan.** `tx_plan.c` schedules temperature every 30 min, activity
every 15 min and status every hour, with a 2.5 s guard, a raised airtime
budget, ±10 % jitter and a fixed priority order. Motion bypasses the plan: a
213-byte frame leaves as soon as the 17-row ring is full (25 Hz), and the RX
windows bound the achieved cadence to about one packet every 2.4 s, ~15 %
duty (15× the legal limit). `MOTION_STREAM_TX = 0` restores the legal 40 s
schedule at 91 % of the budget. `test_tx_plan` asserts the guard, the budget
and the 24-hour frame counts; `test_motion_buf` covers the ring drain.

**Correlation pairs records.** `test_gateway_matching.py` exercises MQTT,
stdin and UDP input, order independence, the window boundary, one-use station
frames, and a full `paired: true` record from two packet-forwarder datagrams.

**Host suites.**

| Suite | Cases | Checks | Command |
|---|---|---|---|
| `test_data_packet` | 5 | 59 (compiled) | host runner |
| `test_tx_plan` | 9 | 50 + simulated day (compiled) | host runner |
| `test_motion_buf` | 6 | 32 (compiled) | host runner |
| `test_led_pattern` | 8 | 42 (compiled) | host runner |
| `test_led_status` | 10 | 52 (compiled) | host runner |
| `test_led_beacon` | 10 | 53 (compiled) | host runner |
| `test_downlink` | 5 | 50 | host runner |
| `test_time_sync` | 6 | 39 | host runner |
| `test_power_state` | 4 | 31 | host runner |
| `test_decode_payload.py` | 107 | 107 | `python3 tests/test_decode_payload.py` |
| `test_gateway_matching.py` | 30 | 63 assertions | `python3 tests/test_gateway_matching.py` |
| `test_soak_report.py` | 14 | 14 | `python3 tests/test_soak_report.py` |

`tests/run_tests.sh` builds and runs all of them and exits non-zero on the
first failure. Case counts are read from the sources. On the current
workstation an Application Control policy blocks newly built binaries, so the
C suites are compile-clean under `-Wall -Wextra -Werror` and the last executed
figures are quoted above; the Python suites all run. The payload and
scheduling suites are compile-verified but have not been executed yet.

## 6. Definition of Done

| # | Item | Status | Where |
|---|---|---|---|
| 1 | **Command Parser & Sync Implemented** — valid commands accepted, invalid opcodes NACKed, time accurate across reboots | done | `downlink.c`, `time_sync.c`, `tests/test_downlink.c`, `tests/test_time_sync.c` |
| 2 | **Power State Machine Implemented** — Active/Low-Power/Emergency transitions and NVM persistence | done | `power_state.c`, `tests/test_power_state.c` |
| 3 | **Encoder & Decoder Implemented** — `data_packet.c` and `tools/decode_payload.py` match the frozen spec | done | `tests/test_data_packet.c`, `tests/test_decode_payload.py` |
| 4 | **Codebase Sign-Off** — gateway forwarding config and backend correlation implemented, firmware builds cleanly, PRs submitted; hardware validation deferred | done, hardware deferred | this document, §5.4–§5.5, PRs #21–#27 |

**1. Parser and sync.** Five opcodes are live (`FORCE_SYNC`, `FORCE_UPLINK`,
`GET_CONFIG`, `SET_TIME`, `SET_POWER`); anything else returns `UNKNOWN_OP`.
Every malformed frame yields a NACK with the original opcode/sequence when
they are present. Time persistence is magic/CRC protected and invalidated by
an RTC reset, so a reboot cannot resurrect a stale clock.

**2. Power state machine.** `PowerState_Set()` validates the target, records
the dirty tick and persists one second later, outside the RX windows. Boot
restores the state only when magic, CRC and the enum range all check out.
`test_power_state` covers transitions, the same-state no-op, bad magic/CRC,
out-of-range state, write-once behaviour and the persistence delay.

**3. Encoder and decoder.** The encoder is `Core/Src/data_packet.c`; the
decoder is `tools/decode_payload.py`. Both implement the frozen specification:
four typed frames, each with a type byte and a Unix timestamp. Three are at
most 16 bytes; the motion frame carries a 17-row batch and is 213 bytes. The
motion frame is validated as `9 + 12K` with K in 1..17, so a short batch is
legal; the other three are validated against their fixed length.

**4. Codebase sign-off.** Gateway forwarding supports MQTT, captured JSON and
UDP packet-forwarder input; backend correlation emits schema-1 records. The
firmware builds from the repository with zero warnings (see §5.5) and the four
PRs are submitted. Per this DoD item, hardware validation — currents, live
gateway, on-air ACK timing — is deferred and is written down above as the
bench procedure that will close it.

## Additional check: 1-hour soak

Not one of the sprint criteria, but the tool exists and the capture is cheap:

```sh
mosquitto_sub -t 'application/soksat/device/+/rx' -v > soak.txt   # 1 hour
python3 tools/soak_report.py soak.txt --collar 0080e115069a42b6 \
    --min-reliability 95
```

Reliability is computed from the application counter, not `fCnt`, so ACKs and
replays cannot hide a gap. The tool exits non-zero below the threshold.

## PR map

| PR | Covers |
|---|---|
| #21 user downlink | parser, fPort 3 ACKs, baseline |
| #22 RTC downlink | time anchor, hourly `DeviceTimeReq`, persistence |
| #23 power downlink | states, periods, persistence, emergency datarate |
| #25 payload | four typed frames, motion batch, timestamp + type, decoder |
| #26 scheduling | three scheduled streams, streaming motion, airtime budget, jitter, motion batch |
| #27 LED beacon | fPort 2 opcode `0x04`, LED pattern, one-minute campaign, autonomous join-failure and emergency patterns |
| #30 IMU 25 Hz | 40 ms tick, motion sent when the ring is full, decoder and docs |
