"""Human Demo telemetry payload codec (COM-01, version 1).

Frame layout: 25-byte header + type-specific body + CRC-16/CCITT-FALSE.
All multi-byte integers are big-endian.

See ``demo/docs/telemetry-payload.md`` for the contract.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Iterable, Sequence

MAGIC = 0xA5
VERSION = 0x01

TYPE_IMU = 0x01
TYPE_TEMPERATURE = 0x02
TYPE_STATUS = 0x03
TYPE_WEIGHT = 0x04
TYPE_NAMES = {
    TYPE_IMU: "imu",
    TYPE_TEMPERATURE: "temperature",
    TYPE_STATUS: "status",
    TYPE_WEIGHT: "weight",
}

HEADER_SIZE = 25
CRC_SIZE = 2
MAX_BODY_LEN = 0xFF

FLAG_TIME_VALID = 1 << 0
FLAG_DATA_VALID = 1 << 1
FLAG_PARTIAL_BATCH = 1 << 2

TEMP_AMBIENT_VALID = 1 << 0
TEMP_OBJECT_VALID = 1 << 1
TEMP_OVERFLOW = 1 << 2

BEACON_ACTIVE = 1 << 0
BEACON_CAMPAIGN = 1 << 1
BEACON_BATTERY_VALID = 1 << 2

WEIGHT_STABLE = 1 << 0
WEIGHT_CALIBRATED = 1 << 1
WEIGHT_OVERLOAD = 1 << 2

ACCEL_LSB_PER_G = 16384.0
GYRO_LSB_PER_DPS = 131.0
STANDARD_GRAVITY = 9.80665
TICK_MS = 40
IMU_MAX_ROWS = 17
IMU_BODY_HEADER = 3
IMU_ROW_SIZE = 12
TEMPERATURE_BODY_SIZE = 5
STATUS_BODY_SIZE = 10
WEIGHT_BODY_SIZE = 9

LED_STATES = {0: "off", 1: "heartbeat", 2: "beacon", 3: "error"}
LAST_COMMANDS = {0: "none", 1: "led_beacon", 2: "pred", 3: "time_sync"}
LAST_RESULTS = {0: "ok", 1: "rejected", 2: "timeout", 3: "unsupported"}
ACTIVITY_LABELS = {
    0: "unknown",
    1: "still",
    2: "walking",
    3: "running",
    4: "sitting",
    5: "standing",
    6: "uncertain",
}


class PayloadError(ValueError):
    """Raised when a frame cannot be decoded or encoded."""


def crc16_ccitt_false(data: bytes) -> int:
    """CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection."""

    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def _device_bytes(device_id: str | bytes) -> bytes:
    if isinstance(device_id, bytes):
        raw = bytes(device_id)
    else:
        text = device_id.replace(":", "").replace("-", "").strip()
        try:
            raw = bytes.fromhex(text)
        except ValueError as exc:
            raise PayloadError(f"device_id is not hex: {device_id!r}") from exc
    if len(raw) != 6:
        raise PayloadError(f"device_id must be 6 bytes, got {len(raw)}")
    return raw


def _device_text(device_id: bytes) -> str:
    return device_id.hex()


def dev_eui_from_mac(device_id: str | bytes) -> str:
    """Return the 8-byte EUI-64 derived from the 6-byte MAC."""

    raw = _device_bytes(device_id)
    return (raw[:3] + b"\xFF\xFE" + raw[3:]).hex()


@dataclass(frozen=True)
class Header:
    type: int
    flags: int
    device_id: str
    sequence_number: int
    timestamp: int
    uptime_ms: int

    @property
    def type_name(self) -> str:
        return TYPE_NAMES.get(self.type, f"unknown({self.type})")

    @property
    def dev_eui(self) -> str:
        return dev_eui_from_mac(self.device_id)

    @property
    def time_valid(self) -> bool:
        return bool(self.flags & FLAG_TIME_VALID)

    @property
    def data_valid(self) -> bool:
        return bool(self.flags & FLAG_DATA_VALID)

    @property
    def partial_batch(self) -> bool:
        return bool(self.flags & FLAG_PARTIAL_BATCH)

    def as_dict(self) -> dict:
        return {
            "type": self.type,
            "type_name": self.type_name,
            "flags": self.flags,
            "time_valid": self.time_valid,
            "data_valid": self.data_valid,
            "device_id": self.device_id,
            "dev_eui": self.dev_eui,
            "sequence_number": self.sequence_number,
            "timestamp": self.timestamp,
            "uptime_ms": self.uptime_ms,
        }


@dataclass(frozen=True)
class ImuRow:
    ax: int
    ay: int
    az: int
    gx: int
    gy: int
    gz: int

    @property
    def ax_g(self) -> float:
        return self.ax / ACCEL_LSB_PER_G

    @property
    def ay_g(self) -> float:
        return self.ay / ACCEL_LSB_PER_G

    @property
    def az_g(self) -> float:
        return self.az / ACCEL_LSB_PER_G

    @property
    def gx_dps(self) -> float:
        return self.gx / GYRO_LSB_PER_DPS

    @property
    def gy_dps(self) -> float:
        return self.gy / GYRO_LSB_PER_DPS

    @property
    def gz_dps(self) -> float:
        return self.gz / GYRO_LSB_PER_DPS

    def as_dict(self) -> dict:
        return {
            "raw": [self.ax, self.ay, self.az, self.gx, self.gy, self.gz],
            "ax_g": round(self.ax_g, 6),
            "ay_g": round(self.ay_g, 6),
            "az_g": round(self.az_g, 6),
            "ax_ms2": round(self.ax_g * STANDARD_GRAVITY, 6),
            "ay_ms2": round(self.ay_g * STANDARD_GRAVITY, 6),
            "az_ms2": round(self.az_g * STANDARD_GRAVITY, 6),
            "gx_dps": round(self.gx_dps, 4),
            "gy_dps": round(self.gy_dps, 4),
            "gz_dps": round(self.gz_dps, 4),
        }


@dataclass(frozen=True)
class ImuFrame:
    header: Header
    tick: int
    rows: tuple[ImuRow, ...]

    @property
    def tick_ms(self) -> int:
        return self.tick * TICK_MS

    def row_tick(self, index: int) -> int:
        return (self.tick - (len(self.rows) - 1 - index)) % 0x10000

    def as_dict(self) -> dict:
        return {
            "header": self.header.as_dict(),
            "tick": self.tick,
            "tick_ms": self.tick_ms,
            "row_count": len(self.rows),
            "rows": [row.as_dict() for row in self.rows],
        }


@dataclass(frozen=True)
class TemperatureFrame:
    header: Header
    ambient_c: float
    object_c: float
    sensor_status: int

    @property
    def ambient_valid(self) -> bool:
        return bool(self.sensor_status & TEMP_AMBIENT_VALID)

    @property
    def object_valid(self) -> bool:
        return bool(self.sensor_status & TEMP_OBJECT_VALID)

    @property
    def overflow(self) -> bool:
        return bool(self.sensor_status & TEMP_OVERFLOW)

    @property
    def temperature_c(self) -> float | None:
        """Single normalized reading: object on MLX frames, ambient on NTC."""

        if self.object_valid:
            return self.object_c
        if self.ambient_valid:
            return self.ambient_c
        return None

    @property
    def sensor(self) -> str:
        """Which sensor produced the temperature frame."""

        if self.object_valid:
            return "mlx90632"
        if self.ambient_valid:
            return "ntc"
        return "none"

    def as_dict(self) -> dict:
        return {
            "header": self.header.as_dict(),
            "ambient_c": self.ambient_c,
            "object_c": self.object_c,
            "temperature_c": self.temperature_c,
            "sensor": self.sensor,
            "sensor_status": self.sensor_status,
            "ambient_valid": self.ambient_valid,
            "object_valid": self.object_valid,
            "overflow": self.overflow,
        }


@dataclass(frozen=True)
class StatusFrame:
    header: Header
    led_state: int
    beacon_flags: int
    flashes_total: int
    flashes_remaining: int
    last_command: int
    last_result: int
    battery_mv: int
    error_code: int

    @property
    def beacon_active(self) -> bool:
        return bool(self.beacon_flags & BEACON_ACTIVE)

    @property
    def campaign_running(self) -> bool:
        return bool(self.beacon_flags & BEACON_CAMPAIGN)

    @property
    def battery_valid(self) -> bool:
        return bool(self.beacon_flags & BEACON_BATTERY_VALID)

    def as_dict(self) -> dict:
        return {
            "header": self.header.as_dict(),
            "led_state": self.led_state,
            "led_state_name": LED_STATES.get(self.led_state, "unknown"),
            "beacon_flags": self.beacon_flags,
            "beacon_active": self.beacon_active,
            "campaign_running": self.campaign_running,
            "battery_valid": self.battery_valid,
            "flashes_total": self.flashes_total,
            "flashes_remaining": self.flashes_remaining,
            "last_command": self.last_command,
            "last_command_name": LAST_COMMANDS.get(self.last_command, "unknown"),
            "last_result": self.last_result,
            "last_result_name": LAST_RESULTS.get(self.last_result, "unknown"),
            "battery_mv": self.battery_mv,
            "error_code": self.error_code,
        }


@dataclass(frozen=True)
class WeightFrame:
    """Weight-station reading (type 0x04).

    ``weight_g`` is the calibrated weight in grams. ``raw_counts`` is the raw
    HX711 value, kept so a recording can be recalibrated offline.
    """

    header: Header
    weight_g: int
    raw_counts: int
    status: int

    @property
    def stable(self) -> bool:
        return bool(self.status & WEIGHT_STABLE)

    @property
    def calibrated(self) -> bool:
        return bool(self.status & WEIGHT_CALIBRATED)

    @property
    def overload(self) -> bool:
        return bool(self.status & WEIGHT_OVERLOAD)

    def as_dict(self) -> dict:
        return {
            "header": self.header.as_dict(),
            "weight_g": self.weight_g,
            "weight_kg": round(self.weight_g / 1000.0, 3),
            "raw_counts": self.raw_counts,
            "status": self.status,
            "stable": self.stable,
            "calibrated": self.calibrated,
            "overload": self.overload,
        }


Frame = ImuFrame | TemperatureFrame | StatusFrame | WeightFrame


def _pack_header(
    frame_type: int,
    flags: int,
    device_id: str | bytes,
    sequence_number: int,
    timestamp: int,
    uptime_ms: int,
    body_len: int,
) -> bytes:
    if not 0 <= body_len <= MAX_BODY_LEN:
        raise PayloadError(f"body_len out of range: {body_len}")
    return (
        bytes([MAGIC, VERSION, frame_type, flags])
        + _device_bytes(device_id)
        + struct.pack(
            ">HQI",
            sequence_number & 0xFFFF,
            timestamp & 0xFFFFFFFFFFFFFFFF,
            uptime_ms & 0xFFFFFFFF,
        )
        + bytes([body_len])
    )


def _finish(header: bytes, body: bytes) -> bytes:
    frame = header + body
    return frame + struct.pack(">H", crc16_ccitt_false(frame))


def _row_values(row: ImuRow | Sequence[int]) -> tuple[int, int, int, int, int, int]:
    if isinstance(row, ImuRow):
        return row.ax, row.ay, row.az, row.gx, row.gy, row.gz
    values = tuple(int(value) for value in row)
    if len(values) != 6:
        raise PayloadError(f"IMU row must have 6 values, got {len(values)}")
    return values  # type: ignore[return-value]


def encode_imu(
    device_id: str | bytes,
    sequence_number: int,
    timestamp: int,
    uptime_ms: int,
    tick: int,
    rows: Iterable[ImuRow | Sequence[int]],
    flags: int | None = None,
) -> bytes:
    row_list = list(rows)
    if not 1 <= len(row_list) <= IMU_MAX_ROWS:
        raise PayloadError(f"IMU frame needs 1..{IMU_MAX_ROWS} rows, got {len(row_list)}")
    body = bytearray(struct.pack(">HB", tick & 0xFFFF, len(row_list)))
    for row in row_list:
        try:
            body += struct.pack(">6h", *_row_values(row))
        except struct.error as exc:
            raise PayloadError(f"IMU row out of int16 range: {row!r}") from exc
    if flags is None:
        flags = FLAG_DATA_VALID
        if timestamp:
            flags |= FLAG_TIME_VALID
        if len(row_list) < IMU_MAX_ROWS:
            flags |= FLAG_PARTIAL_BATCH
    header = _pack_header(
        TYPE_IMU, flags, device_id, sequence_number, timestamp, uptime_ms, len(body)
    )
    return _finish(header, bytes(body))


def _centi(value: float | None) -> int:
    if value is None:
        return 0
    scaled = int(round(value * 100.0))
    return max(-32768, min(32767, scaled))


def encode_temperature(
    device_id: str | bytes,
    sequence_number: int,
    timestamp: int,
    uptime_ms: int,
    ambient_c: float | None,
    object_c: float | None,
    sensor_status: int | None = None,
    flags: int | None = None,
) -> bytes:
    status = 0
    if ambient_c is not None:
        status |= TEMP_AMBIENT_VALID
    if object_c is not None:
        status |= TEMP_OBJECT_VALID
    if sensor_status is not None:
        status = sensor_status
    body = struct.pack(">hhB", _centi(ambient_c), _centi(object_c), status)
    if flags is None:
        flags = FLAG_DATA_VALID if status & 0x03 else 0
        if timestamp:
            flags |= FLAG_TIME_VALID
    header = _pack_header(
        TYPE_TEMPERATURE,
        flags,
        device_id,
        sequence_number,
        timestamp,
        uptime_ms,
        len(body),
    )
    return _finish(header, body)


def encode_status(
    device_id: str | bytes,
    sequence_number: int,
    timestamp: int,
    uptime_ms: int,
    led_state: int,
    beacon_flags: int,
    flashes_total: int,
    flashes_remaining: int,
    last_command: int,
    last_result: int,
    battery_mv: int = 0,
    error_code: int = 0,
    flags: int | None = None,
) -> bytes:
    body = struct.pack(
        ">6BH2B",
        led_state & 0xFF,
        beacon_flags & 0xFF,
        flashes_total & 0xFF,
        flashes_remaining & 0xFF,
        last_command & 0xFF,
        last_result & 0xFF,
        battery_mv & 0xFFFF,
        error_code & 0xFF,
        0,
    )
    if flags is None:
        flags = FLAG_DATA_VALID
        if timestamp:
            flags |= FLAG_TIME_VALID
    header = _pack_header(
        TYPE_STATUS, flags, device_id, sequence_number, timestamp, uptime_ms, len(body)
    )
    return _finish(header, body)


def encode_weight(
    device_id: str | bytes,
    sequence_number: int,
    timestamp: int,
    uptime_ms: int,
    weight_g: int,
    raw_counts: int = 0,
    status: int = 0,
    flags: int | None = None,
) -> bytes:
    body = struct.pack(
        ">iiB",
        max(-(2**31), min(2**31 - 1, int(weight_g))),
        max(-(2**31), min(2**31 - 1, int(raw_counts))),
        status & 0xFF,
    )
    if flags is None:
        flags = FLAG_DATA_VALID if status & (WEIGHT_STABLE | WEIGHT_CALIBRATED) else 0
        if timestamp:
            flags |= FLAG_TIME_VALID
    header = _pack_header(
        TYPE_WEIGHT, flags, device_id, sequence_number, timestamp, uptime_ms, len(body)
    )
    return _finish(header, body)


def decode_frame(data: bytes) -> Frame:
    if len(data) < HEADER_SIZE + CRC_SIZE:
        raise PayloadError(f"frame too short: {len(data)} bytes")
    if data[0] != MAGIC:
        raise PayloadError(f"bad magic 0x{data[0]:02X}")
    if data[1] != VERSION:
        raise PayloadError(f"unsupported version 0x{data[1]:02X}")

    frame_type = data[2]
    flags = data[3]
    device_id = _device_text(data[4:10])
    sequence_number, timestamp, uptime_ms = struct.unpack(">HQI", data[10:24])
    body_len = data[24]
    total = HEADER_SIZE + body_len + CRC_SIZE
    if len(data) != total:
        raise PayloadError(f"frame length {len(data)} != {total} for body_len {body_len}")

    expected_crc = struct.unpack(">H", data[-2:])[0]
    actual_crc = crc16_ccitt_false(data[:-2])
    if expected_crc != actual_crc:
        raise PayloadError(
            f"bad crc 0x{expected_crc:04X} != 0x{actual_crc:04X}"
        )

    body = data[HEADER_SIZE:-CRC_SIZE]
    header = Header(
        type=frame_type,
        flags=flags,
        device_id=device_id,
        sequence_number=sequence_number,
        timestamp=timestamp,
        uptime_ms=uptime_ms,
    )

    if frame_type == TYPE_IMU:
        if body_len < IMU_BODY_HEADER:
            raise PayloadError(f"IMU body too short: {body_len}")
        tick, row_count = struct.unpack(">HB", body[:IMU_BODY_HEADER])
        if not 1 <= row_count <= IMU_MAX_ROWS:
            raise PayloadError(f"IMU row_count out of range: {row_count}")
        expected_body = IMU_BODY_HEADER + IMU_ROW_SIZE * row_count
        if body_len != expected_body:
            raise PayloadError(
                f"IMU body_len {body_len} != {expected_body} for {row_count} rows"
            )
        rows = tuple(
            ImuRow(*struct.unpack(">6h", body[offset : offset + IMU_ROW_SIZE]))
            for offset in range(
                IMU_BODY_HEADER, IMU_BODY_HEADER + IMU_ROW_SIZE * row_count, IMU_ROW_SIZE
            )
        )
        return ImuFrame(header=header, tick=tick, rows=rows)

    if frame_type == TYPE_TEMPERATURE:
        if body_len != TEMPERATURE_BODY_SIZE:
            raise PayloadError(f"temperature body_len {body_len} != {TEMPERATURE_BODY_SIZE}")
        ambient_raw, object_raw, sensor_status = struct.unpack(">hhB", body)
        return TemperatureFrame(
            header=header,
            ambient_c=ambient_raw / 100.0,
            object_c=object_raw / 100.0,
            sensor_status=sensor_status,
        )

    if frame_type == TYPE_STATUS:
        if body_len != STATUS_BODY_SIZE:
            raise PayloadError(f"status body_len {body_len} != {STATUS_BODY_SIZE}")
        (
            led_state,
            beacon_flags,
            flashes_total,
            flashes_remaining,
            last_command,
            last_result,
            battery_mv,
            error_code,
            _reserved,
        ) = struct.unpack(">6BH2B", body)
        return StatusFrame(
            header=header,
            led_state=led_state,
            beacon_flags=beacon_flags,
            flashes_total=flashes_total,
            flashes_remaining=flashes_remaining,
            last_command=last_command,
            last_result=last_result,
            battery_mv=battery_mv,
            error_code=error_code,
        )

    if frame_type == TYPE_WEIGHT:
        if body_len != WEIGHT_BODY_SIZE:
            raise PayloadError(f"weight body_len {body_len} != {WEIGHT_BODY_SIZE}")
        weight_g, raw_counts, status = struct.unpack(">iiB", body)
        return WeightFrame(
            header=header,
            weight_g=weight_g,
            raw_counts=raw_counts,
            status=status,
        )

    raise PayloadError(f"unknown frame type 0x{frame_type:02X}")


def frame_to_dict(frame: Frame) -> dict:
    return frame.as_dict()


class FrameStream:
    """Incremental parser for raw telemetry frames (serial, TCP)."""

    def __init__(self) -> None:
        self._buffer = bytearray()
        self.crc_errors = 0
        self.malformed = 0
        self.last_error: str | None = None

    @property
    def buffered(self) -> int:
        return len(self._buffer)

    @property
    def errors(self) -> dict[str, int]:
        return {"crc": self.crc_errors, "malformed": self.malformed}

    def feed_raw(self, data: bytes) -> list[tuple[bytes, Frame]]:
        """Incrementally parse frames and keep the original wire bytes."""

        self._buffer += data
        frames: list[tuple[bytes, Frame]] = []
        while True:
            index = self._buffer.find(MAGIC)
            if index < 0:
                self._buffer.clear()
                break
            if index:
                del self._buffer[:index]
            if len(self._buffer) < HEADER_SIZE:
                break
            total = HEADER_SIZE + self._buffer[24] + CRC_SIZE
            if len(self._buffer) < total:
                break
            candidate = bytes(self._buffer[:total])
            try:
                frame = decode_frame(candidate)
            except PayloadError as exc:
                self.last_error = str(exc)
                if self.last_error.startswith("bad crc"):
                    self.crc_errors += 1
                else:
                    self.malformed += 1
                # Resynchronise on the next magic instead of retrying every
                # byte of the corrupt candidate (which would over-count).
                next_index = self._buffer.find(MAGIC, 1)
                if next_index < 0:
                    self._buffer.clear()
                    break
                del self._buffer[:next_index]
                continue
            del self._buffer[:total]
            frames.append((candidate, frame))
        if len(self._buffer) > 4 * MAX_BODY_LEN:
            self._buffer.clear()
        return frames

    def feed(self, data: bytes) -> list[Frame]:
        return [frame for _raw, frame in self.feed_raw(data)]


class BleChunkReassembler:
    """Reassembles the BLE chunk envelope (0x01 start, 0x02 continuation)."""

    START = 0x01
    CONTINUE = 0x02

    def __init__(self) -> None:
        self._buffer = bytearray()
        self._expected: int | None = None

    def feed(self, chunk: bytes) -> list[bytes]:
        if not chunk:
            return []
        marker, payload = chunk[0], chunk[1:]
        if marker == self.START:
            self._buffer = bytearray(payload)
            self._expected = None
        elif marker == self.CONTINUE:
            if not self._buffer:
                return []
            self._buffer += payload
        else:
            return []

        if self._expected is None and len(self._buffer) >= HEADER_SIZE:
            if self._buffer[0] != MAGIC:
                self._buffer.clear()
                return []
            self._expected = HEADER_SIZE + self._buffer[24] + CRC_SIZE

        if self._expected is not None and len(self._buffer) >= self._expected:
            frame = bytes(self._buffer[: self._expected])
            self._buffer.clear()
            self._expected = None
            return [frame]
        return []


def decode_stream(data: bytes) -> list[Frame]:
    return FrameStream().feed(data)


def activity_label(value: int) -> str:
    return ACTIVITY_LABELS.get(value, "unknown")
