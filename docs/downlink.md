# Downlink commands (fPort 2) and ACKs (fPort 3)

Class A: the command arrives in the RX1/RX2 window that follows an uplink.
`HandleDownlink()` runs in that wake cycle, performs the action and queues
the ACK, which the main loop hands to the modem immediately.

## Command frame (fPort 2)

| Off | Sz | Field | Notes |
|---|---|---|---|
| +0 | 1 | version | must be `0x01` |
| +1 | 1 | opcode | see below |
| +2 | 1 | sequence | echoed in the ACK |
| +3 | 1 | length (N) | must satisfy `4 + N == frame length` |
| +4 | N | arguments | per opcode |

A wrong version, a truncated frame and an over-long frame are all rejected:
the declared length must account for the entire payload.

## ACK frame (fPort 3)

| Off | Sz | Field |
|---|---|---|
| +0 | 1 | version `0x01` |
| +1 | 1 | opcode, echoed |
| +2 | 1 | sequence, echoed |
| +3 | 1 | result |
| +4 | M | optional response data |

| Result | Meaning |
|---|---|
| `0x00` | OK |
| `0x01` | unknown opcode |
| `0x02` | bad version |
| `0x03` | bad length |
| `0x04` | recognised but not implemented |
| `0x05` | internal failure |
| `0x06` | not joined |
| `0x07` | invalid argument |

## Opcodes

| Opcode | Name | Args | Action |
|---|---|---|---|
| `0x01` | FORCE_SYNC | 0 | queue `DeviceTimeReq` |
| `0x02` | FORCE_UPLINK | 0 | send one temperature frame now |
| `0x03` | GET_CONFIG | 0 | 16-byte configuration snapshot |
| **`0x04`** | **LED_BEACON** | **1** | **flash the status LED N times** |
| `0x10` | SET_TIME | 4 | set the wall clock (Unix seconds, BE) |
| `0x20` | SET_POWER | 1 | 0 active, 1 low-power, 2 emergency |

### LED_BEACON (0x04)

- Argument 1 byte: flashes per burst. `0` selects the default (3 flashes);
  valid explicit counts are 1..10, anything above returns `INVALID_ARG`.
- Waveform: 100 ms on, 150 ms off. Three flashes take 600 ms.
- **One-minute campaign.** The burst repeats after a 1 s gap for **60 s**,
  then stops until the next downlink. With the default 3-flash burst the
  cycle is 1.6 s, so 38 bursts fit in the minute (last one ends at 59.8 s).
- The first burst starts **inside the same wake cycle** as the downlink; the
  ACK is queued immediately and sent on fPort 3.
- The main loop caps its sleep to the next on/off edge and to the next burst,
  so the timing holds across the 1 s gaps without another timer.
- The autonomous status patterns are held off for the whole campaign plus
  1 s, so the beacon is never mixed with a join-failure or emergency burst.
- Cost with the 3-flash default at a 2 mA LED: 22.8 s lit in 60 s, ~38 %
  duty for that minute (~760 uA average). Include it in the DMM run.
- The pin is board-specific: `LED_GPIO_PORT` / `LED_GPIO_PIN` in `led.h`
  default to PB5, active high. Override them for the new board.

### Status patterns (no downlink)

Two conditions drive the LED by themselves, so a collar can be read in the
pen without sending anything:

| Condition | Pattern | Repeat | Meaning |
|---|---|---|---|
| `JOINFAIL`, still unjoined | 2 flashes (350 ms) | every 10 s | not on the network |
| `POWER_STATE_EMERGENCY` | 5 flashes (1.1 s) | every 60 s | critical battery / throttled |

- The join pattern starts only after a real `JOINFAIL`; a normal boot or a
  first join stays dark. `JOINED` clears it and `RESET` re-arms the attempt.
- Emergency comes from `PowerState_Get()`, so a `SET_POWER 2` downlink and the
  local low-battery guard produce the same pattern.
- Priority is beacon > emergency > failed join. Status patterns never restart
  each other; a beacon preempts one and the status pattern resumes on its next
  slot.
- After a beacon campaign the status patterns stay quiet for the whole 60 s
  plus 1 s, so the locator is never mixed with a status burst.
- The main loop caps its sleep to the next start (and to every on/off edge
  while flashing), so there is no extra timer.
- Cost at a 2 mA LED is about 70 uA while unjoined and 37 uA in emergency;
  include both in the DMM measurement.
- `test_led_status` covers the scheduler.

## Acceptance evidence

| Criterion | Where |
|---|---|
| Frame received in RX1/RX2 and parsed | `HandleDownlink()` + `test_downlink` (50 checks) |
| Peripheral action within one cycle | `Led_Beacon()` called before the ACK is queued; `test_led_pattern` (42 checks) |
| One-minute locating campaign | `LedBeacon_Start()`/`LedBeacon_Poll()`; `test_led_beacon` (53 checks) |
| Autonomous join/emergency patterns | `LedStatus_Poll()` in the main loop; `test_led_status` (52 checks) |
| ACK on fPort 3 | `QueueAck()` → `smtc_modem_request_uplink(port 3)` |
