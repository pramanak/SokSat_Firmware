#!/usr/bin/env python3
"""
decode_payload.py - Soksat uplink payload decoder.

The three control frames are at most 16 bytes; the motion frame carries a
batch of up to 17 samples. All of them start with a header:

    offset  size  field
    ------  ----  -----------------------------------------------
    0       1     marker     0xA5
    1       1     type       1 temp, 2 motion, 3 activity, 4 status
    2       1     counter    per-type application counter
    3       1     flags      temp, activity and status only
    4       4     timestamp  uint32 BE, Unix seconds, 0 = not synced

Frames are told apart by the type byte:

    type 1  temp      14 bytes
    type 2  motion    9 + 12K bytes, K = 1..17 (9..213)
    type 3  activity  14 bytes
    type 4  status    16 bytes

The motion frame has no flags byte: bytes 3..6 are the timestamp and a
16-bit tick follows at 7. Each row is six big-endian int16 values
(ax ay az gx gy gz). Only the newest tick is on the wire; earlier rows
count down from it.

Output contract: acceleration is always in g and angular rate in deg/s,
as floats. Missing values are null, never NaN. Add --raw to also get the
raw ADC counts per row.

Usage:
    python3 decode_payload.py A50100...
    python3 decode_payload.py --base64 AQcJ5gxO+y4AAAgAC8Q=
    python3 decode_payload.py --raw A50207...
    cat payloads.txt | python3 decode_payload.py -
"""

import argparse
import base64
import json
import sys
from typing import Optional

MARKER = 0xA5

TYPE_TEMP = 1
TYPE_MOTION = 2
TYPE_ACTIVITY = 3
TYPE_STATUS = 4

LAYOUTS = {
    TYPE_TEMP: ("temperature", 14),
    TYPE_ACTIVITY: ("activity", 14),
    TYPE_STATUS: ("status", 16),
}

MOTION_HEADER_SIZE = 9
MOTION_ROW_SIZE = 12
MOTION_MAX_ROWS = 17
MOTION_MAX_SIZE = MOTION_HEADER_SIZE + MOTION_ROW_SIZE * MOTION_MAX_ROWS
TICK_MS = 40

TEMP_SCALE = 100.0
ACCEL_COUNTS_PER_G = 16384.0
GYRO_COUNTS_PER_DPS = 131.0
VIBRATION_MG_PER_LSB = 8
SNR_QUARTER_DB = 4.0

FLAG_TIME_VALID = 0x01
FLAG_IMU_OK = 0x02
FLAG_TEMP_OK = 0x04
FLAG_BACKLOG = 0x08


class DecodeError(ValueError):
    """Raised when a payload cannot be decoded."""


def _to_signed16(value: int) -> int:
    """Reinterpret an unsigned 16-bit value as two's complement."""
    return value - 0x10000 if value & 0x8000 else value


def _to_signed8(value: int) -> int:
    return value - 0x100 if value & 0x80 else value


def _raw16(payload: bytes, offset: int) -> int:
    return (payload[offset] << 8) | payload[offset + 1]


def _raw32(payload: bytes, offset: int) -> int:
    return int.from_bytes(payload[offset:offset + 4], "big")


def frame_layout(payload: bytes) -> str:
    """
    Classify a collar payload by its type byte and validate the length.

    Raises DecodeError when the marker, type or length is not a valid
    collar frame.
    """
    if len(payload) < 3:
        raise DecodeError(f"expected at least 3 bytes, got {len(payload)}")

    if payload[0] != MARKER:
        raise DecodeError(
            f"bad marker 0x{payload[0]:02X}, expected 0x{MARKER:02X}")

    if payload[1] == TYPE_MOTION:
        body = len(payload) - MOTION_HEADER_SIZE
        if body <= 0:
            raise DecodeError(f"motion frame too short: {len(payload)} bytes")
        if body % MOTION_ROW_SIZE != 0:
            raise DecodeError(f"invalid motion frame length {len(payload)}")
        if body // MOTION_ROW_SIZE > MOTION_MAX_ROWS:
            raise DecodeError(f"too many motion rows: {body // MOTION_ROW_SIZE}")
        return "motion"

    entry = LAYOUTS.get(payload[1])
    if entry is None:
        raise DecodeError(f"unknown frame type 0x{payload[1]:02X}")

    name, size = entry
    if len(payload) != size:
        raise DecodeError(
            f"{name} frame must be {size} bytes, got {len(payload)}")

    return name


def is_collar_frame(payload: bytes) -> bool:
    """True when the bytes are a well-formed typed collar frame."""
    try:
        frame_layout(payload)
        return True
    except DecodeError:
        return False


def decode(payload: bytes, include_raw: bool = False) -> dict:
    """Decode one collar payload into a dict.

    Sensor values are always floats in engineering units: acceleration in g
    and angular rate in deg/s. Missing data is None (JSON null), never NaN.
    Raw ADC counts are only added when @p include_raw is true.
    """
    layout = frame_layout(payload)

    if layout == "temperature":
        return _decode_temp(payload)
    if layout == "motion":
        return _decode_motion(payload, include_raw)
    if layout == "activity":
        return _decode_activity(payload)
    return _decode_status(payload)


def _decode_temp(payload: bytes) -> dict:
    flags = payload[3]
    frame = {
        "layout": "temperature",
        "counter": payload[2],
        "timestamp": _raw32(payload, 4),
        "flags": flags,
    }

    if flags & FLAG_TEMP_OK:
        frame["temp_amb_c"] = round(
            _to_signed16(_raw16(payload, 8)) / TEMP_SCALE, 2)
        frame["temp_obj_c"] = round(
            _to_signed16(_raw16(payload, 10)) / TEMP_SCALE, 2)
    else:
        # A failed read must not look like a real 0 degC measurement.
        frame["temp_amb_c"] = None
        frame["temp_obj_c"] = None

    frame["battery_mv"] = _raw16(payload, 12)
    return frame


def _decode_motion(payload: bytes, include_raw: bool = False) -> dict:
    timestamp = _raw32(payload, 3)
    tick = _raw16(payload, 7)
    count = (len(payload) - MOTION_HEADER_SIZE) // MOTION_ROW_SIZE
    rows = []

    for index in range(count):
        base = MOTION_HEADER_SIZE + index * MOTION_ROW_SIZE
        ax = _to_signed16(_raw16(payload, base))
        ay = _to_signed16(_raw16(payload, base + 2))
        az = _to_signed16(_raw16(payload, base + 4))
        gx = _to_signed16(_raw16(payload, base + 6))
        gy = _to_signed16(_raw16(payload, base + 8))
        gz = _to_signed16(_raw16(payload, base + 10))

        rows.append({
            # Only the newest tick is on the wire; the rest count down.
            "tick": (tick - (count - 1 - index)) % 65536,
            "ax_g": round(ax / ACCEL_COUNTS_PER_G, 6),
            "ay_g": round(ay / ACCEL_COUNTS_PER_G, 6),
            "az_g": round(az / ACCEL_COUNTS_PER_G, 6),
            "gx_dps": round(gx / GYRO_COUNTS_PER_DPS, 3),
            "gy_dps": round(gy / GYRO_COUNTS_PER_DPS, 3),
            "gz_dps": round(gz / GYRO_COUNTS_PER_DPS, 3),
            **({"raw": {"ax": ax, "ay": ay, "az": az,
                        "gx": gx, "gy": gy, "gz": gz}}
               if include_raw else {}),
        })

    return {
        "layout": "motion",
        "counter": payload[2],
        "timestamp": timestamp,
        "tick": tick,
        "payload_hex": payload.hex(),
        "rows": rows,
    }


def _decode_activity(payload: bytes) -> dict:
    flags = payload[3]
    frame = {
        "layout": "activity",
        "counter": payload[2],
        "timestamp": _raw32(payload, 4),
        "flags": flags,
    }

    if flags & FLAG_IMU_OK:
        frame["head_down_pct"] = payload[8]
        frame["activity_index"] = payload[9]
        frame["steps"] = _raw16(payload, 10)
        frame["bouts"] = payload[12]
        frame["vibration_mg"] = payload[13] * VIBRATION_MG_PER_LSB
    else:
        # No IMU samples since the last frame: nothing was summarised.
        frame["head_down_pct"] = None
        frame["activity_index"] = None
        frame["steps"] = None
        frame["bouts"] = None
        frame["vibration_mg"] = None

    return frame


def _decode_status(payload: bytes) -> dict:
    return {
        "layout": "status",
        "counter": payload[2],
        "timestamp": _raw32(payload, 4),
        "flags": payload[3],
        "uptime_min": _raw16(payload, 8),
        "rssi_dbm": _to_signed8(payload[10]),
        "snr_db": round(_to_signed8(payload[11]) / SNR_QUARTER_DB, 2),
        "samples_dropped": _raw16(payload, 12),
        "tx_retries": payload[14],
        "state": payload[15] & 0x03,
        "backlog": payload[15] >> 2,
    }


MEASUREMENT = "lora_rx"


def records(payload: bytes, dev_eui: str, gateway_id: Optional[str] = None,
            data_rate: Optional[str] = None) -> list:
    """One Influx point per row (motion) or per frame (other types).

    Tags are always strings: dev_eui, type, gateway_id, data_rate. The point
    time comes from the frame timestamp, shifted by the tick offset for each
    motion row. Missing fields are omitted, never written as NaN.
    """
    decoded = decode(payload)
    layout = decoded["layout"]
    timestamp = decoded["timestamp"]
    tags = {"dev_eui": str(dev_eui), "type": layout}
    if gateway_id is not None:
        tags["gateway_id"] = str(gateway_id)
    if data_rate is not None:
        tags["data_rate"] = str(data_rate)

    points = []

    if layout == "motion":
        payload_hex = decoded["payload_hex"]
        newest = decoded["tick"]
        for row in decoded["rows"]:
            delta = (row["tick"] - newest + 32768) % 65536 - 32768
            fields = {key: value for key, value in row.items()
                      if key != "tick"}
            fields["tick"] = row["tick"]
            fields["counter"] = decoded["counter"]
            fields["payload_hex"] = payload_hex
            time_ns = None
            if timestamp:
                time_ns = int(round(
                    (timestamp + delta * TICK_MS / 1000.0) * 1e9))
            points.append({"measurement": MEASUREMENT, "tags": dict(tags),
                           "time_ns": time_ns, "fields": fields})
        return points

    fields = {key: value for key, value in decoded.items()
              if key not in ("layout", "timestamp") and value is not None}
    time_ns = int(timestamp * 1e9) if timestamp else None
    points.append({"measurement": MEASUREMENT, "tags": tags,
                   "time_ns": time_ns, "fields": fields})
    return points


def _tag_escape(value: str) -> str:
    return (str(value).replace("\\", "\\\\").replace(" ", "\\ ")
            .replace(",", "\\,").replace("=", "\\="))


def _field_value(value) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return f"{value}i"
    if isinstance(value, float):
        return repr(value)
    escaped = str(value).replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def line_protocol(payload: bytes, dev_eui: str,
                  gateway_id: Optional[str] = None,
                  data_rate: Optional[str] = None) -> list:
    """Influx line-protocol lines for one payload, without newlines."""
    lines = []

    for point in records(payload, dev_eui, gateway_id, data_rate):
        fields = ",".join(
            f"{key}={_field_value(value)}"
            for key, value in point["fields"].items() if value is not None)
        if not fields:
            continue

        tags = ",".join(f"{key}={_tag_escape(value)}"
                        for key, value in point["tags"].items())
        prefix = (f"{point['measurement']},{tags}" if tags
                  else point["measurement"])
        if point["time_ns"] is not None:
            lines.append(f"{prefix} {fields} {point['time_ns']}")
        else:
            lines.append(f"{prefix} {fields}")

    return lines


def decode_hex(text: str, include_raw: bool = False) -> dict:
    """Decode a hex string (whitespace and 0x prefixes tolerated)."""
    cleaned = text.strip().replace("0x", "").replace("0X", "")
    cleaned = "".join(cleaned.split())
    try:
        payload = bytes.fromhex(cleaned)
    except ValueError as exc:
        raise DecodeError(f"invalid hex: {exc}") from exc
    return decode(payload, include_raw)


def decode_base64(text: str, include_raw: bool = False) -> dict:
    """Decode a base64 string, as emitted by the packet forwarder."""
    try:
        payload = base64.b64decode(text.strip(), validate=True)
    except Exception as exc:  # noqa: BLE001 - surfaced as DecodeError
        raise DecodeError(f"invalid base64: {exc}") from exc
    return decode(payload, include_raw)


def payload_bytes(text: str, is_base64: bool = False) -> bytes:
    """Parse a hex or base64 payload string."""
    if is_base64:
        try:
            return base64.b64decode(text.strip(), validate=True)
        except Exception as exc:  # noqa: BLE001 - surfaced as DecodeError
            raise DecodeError(f"invalid base64: {exc}") from exc
    cleaned = text.strip().replace("0x", "").replace("0X", "")
    cleaned = "".join(cleaned.split())
    try:
        return bytes.fromhex(cleaned)
    except ValueError as exc:
        raise DecodeError(f"invalid hex: {exc}") from exc


def main(argv: Optional[list] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("payload", help="hex payload, or '-' to read stdin")
    parser.add_argument("--base64", action="store_true",
                        help="input is base64 instead of hex")
    parser.add_argument("--raw", action="store_true",
                        help="also include the raw ADC counts per row")
    parser.add_argument("--influx", action="store_true",
                        help="print Influx line protocol instead of JSON")
    parser.add_argument("--dev-eui", default=None,
                        help="collar DevEUI tag (required with --influx)")
    parser.add_argument("--gateway-id", default=None,
                        help="gateway id tag")
    parser.add_argument("--data-rate", default=None,
                        help="LoRa data rate tag")
    args = parser.parse_args(argv)

    if args.influx and not args.dev_eui:
        parser.error("--influx requires --dev-eui")

    def emit(text: str) -> None:
        if args.influx:
            for line in line_protocol(payload_bytes(text, args.base64),
                                      args.dev_eui, args.gateway_id,
                                      args.data_rate):
                print(line)
        else:
            decoded = (decode_base64(text, args.raw) if args.base64
                       else decode_hex(text, args.raw))
            print(json.dumps(decoded, indent=2, sort_keys=True,
                             allow_nan=False))

    try:
        if args.payload == "-":
            for line in sys.stdin:
                line = line.strip()
                if line:
                    emit(line)
        else:
            emit(args.payload)
    except DecodeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
