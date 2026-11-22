# Transmission scheduling

One radio, one modem alarm. The IMU stream sends whenever a full packet is
ready; the three small frames are scheduled by `tx_plan.c`, and `lora_app.c`
builds and sends all of them.

## Streams

| Stream | When | Airtime per frame |
|---|---|---|
| motion (17 rows) | **as soon as the ring is full** (680 ms of 25 Hz data) | 359 ms |
| temp | every 30 min | 67 ms |
| activity | every 15 min | 67 ms |
| status | every 60 min | 67 ms |

The AS923 budget is **1 % = 36 s per hour**. Streaming requests about 88
motion frames per minute, but the LoRaWAN MAC must open RX1 (+1 s) and RX2
(+2 s) after every uplink, so the radio settles at roughly **one frame per
2.4 s**. That is **~15 % duty, 15× the legal limit**: the MAC duty-cycle check
is disabled (`smtc_modem_debug_set_duty_cycle_state(false)`) and the software
budget is raised to the full hour. `MOTION_STREAM_TX = 0` in `lora_app.c`
restores the legal scheduled cadence.

## Sampling

The IMU is sampled **continuously at 25 Hz**: a 40 ms timer sets a flag and the
main loop performs the I2C read, so no blocking transaction runs in the
interrupt context. Samples go into a 17-row ring (`motion_buf.c`). As soon as
the ring is full the frame is sent and the ring is cleared; samples overwritten
while the radio is busy are counted in `MotionBuf_Dropped()`.

At 25 Hz a minute holds 1 500 samples and a frame carries 17. With the radio
achieving ~25 frames per minute, about **28 %** of the samples reach the
network (25 500 of 90 000 per hour); the rest only feed the activity summary.
The 2.4 s floor, not the sampler, is the limit.

**Power cost.** The MPU6050 with the gyro enabled draws ~3.9 mA while sampling,
and the stream adds ~6.8 mA of radio average (15 % of ~45 mA). On an 8 800 mAh
cell that is roughly **three to four weeks** with the radio running
continuously. `MOTION_STREAM_TX = 0` drops the radio term to ~0.45 mA.

## Rules

1. **Stream first.** The motion stream bypasses the plan: it does not wait for
   a slot, a guard or a budget, and a failed frame is dropped rather than
   parked (the next window is already newer).
2. **2.5 s guard.** After a scheduled transmission the plan refuses to send for
   2500 ms, so RX1 and RX2 always complete. A stream frame that is requested
   during this time is queued by the MAC and leaves after the windows.
3. **Airtime budget.** Scheduled frames are charged `TxPlan_AirtimeMs(slot)`
   per frame; a frame that would overdraw stays due and the next slot retries.
4. **Priority among scheduled frames.** temperature, activity, status, in that
   order. A small frame due while a motion frame is in flight stays due.
5. **No drift.** On send, a scheduled stream's nominal time advances by exactly
   one period, and jitter is re-applied to that nominal time.
6. **Jitter.** ±10 % of the period, so nodes powered on together do not
   transmit in lockstep.
7. **Forced uplinks** (button, `FORCE_UPLINK`) send one temperature frame
   immediately and do not disturb the plan.

## Worked minute

```
:00.000  motion batch  (359 ms on air, 17 samples)
:02.400  motion batch  (17 newest samples; ~23 dropped)
:04.800  motion batch
         ...
         temp / activity / status slot into the gaps when due
```

Between two motion frames the ring fills in 680 ms and then overwrites, so a
frame carries the newest 680 ms window, not the whole 2.4 s.

## Accounting

`tests/test_tx_plan.c` simulates 24 hours at 1 s resolution and asserts:

- every gap between scheduled transmissions is at least 2.5 s;
- the hourly airtime never exceeds the raised budget;
- the scheduled temp/activity/status counts, ±1;
- jitter stays inside ±10 % and does not accumulate.

The streaming path is not simulated: its rate depends on the MAC's RX timing
and is measured on hardware.

## Streaming mode

`MOTION_STREAM_TX` (`lora_app.c`) selects the motion path:

```c
#define MOTION_STREAM_TX 1   /* 1 = send when full, 0 = legal 40 s schedule */
```

| | Stream (current) | Legal schedule |
|---|---|---|
| Motion trigger | ring full (680 ms of data) | every 40 s |
| Achieved cadence | ~2.4 s (RX-limited) | 40 s |
| Frames/h | ~1 500 | 90 |
| Duty cycle | **~15 %** (15× legal) | 0.9 % |
| Samples sent/h | ~25 500 | 1 530 |

RX windows stay enabled, so downlinks, ACKs and time sync keep working.
Streaming is the current requirement; switch to 0 before regulatory sign-off.

## State changes

`TxPlan_SetPeriod()` affects only the scheduled motion stream, which is
disabled while streaming. When the IMU is off (low-power, emergency) the sample
timer stops, the ring stops filling, and no motion frame is sent.
