"""Tests for the COM-01 telemetry payload codec."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))

from app import payload  # noqa: E402

TEMPERATURE_HEX = (
    "a5 01 02 03 30 76 f5 f4 18 7a 00 2a 00 00 01 a2 "
    "02 b2 c5 00 00 03 0d 40 05 09 29 0e 58 03 55 c5"
)

STATUS_HEX = (
    "a5 01 03 03 30 76 f5 f4 18 7a 00 07 00 00 01 a2 "
    "02 b2 c5 00 00 03 0d 40 0a 02 01 05 03 01 00 0f "
    "ac 00 00 69 38"
)

WEIGHT_HEX = (
    "a5 01 04 03 30 76 f5 f4 18 7a 00 09 00 00 01 a2 "
    "02 b2 c5 00 00 04 93 e0 09 00 00 be 6e 00 12 d6 "
    "87 03 42 1d"
)

IMU_HEX = (
    "a5 01 01 03 30 76 f5 f4 18 7a 04 d2 00 00 01 a2 "
    "02 b2 c5 00 00 03 0d 40 cf 13 88 11 00 00 00 00 "
    "4b 37 00 00 00 00 04 4e 00 b8 09 cb 55 af 05 98 "
    "00 eb 05 15 01 66 11 9d 5b c9 0a 0f 01 ca 04 d6 "
    "02 02 15 e4 5c 4d 0c 81 02 92 03 9d 02 84 15 c4 "
    "57 1f 0c 6e 03 38 01 ab 02 e5 11 42 4d 4a 09 db "
    "03 b4 ff 63 03 21 09 48 40 c9 05 4d 04 00 fd 3a "
    "03 33 ff 70 34 1f ff ae 04 18 fb a0 03 1c f5 b5 "
    "29 d9 fa 1f 03 fa fa e8 02 dc ee 0b 24 08 f5 bf "
    "03 a9 fb 36 02 77 e9 ff 23 d7 f3 6f 03 27 fc 7a "
    "01 f2 ea 60 29 51 f3 a6 02 7d fe 74 01 53 ef 1b "
    "33 5b f6 5a 01 b2 00 be 00 a4 f7 3c 3f f0 fa fe "
    "00 d1 02 e1 ff eb 01 20 4c 89 00 a5 ff e6 04 70 "
    "ff 34 0a cb 56 9b 06 2a fe fb 05 1b fe 88 12 49 "
    "5c 22 0a 72 fe 1e 04 be 18 32"
)


def golden(hex_text: str) -> bytes:
    return bytes.fromhex(hex_text)


def with_crc(data: bytes) -> bytes:
    body = bytearray(data[:-2])
    return bytes(body) + payload.crc16_ccitt_false(body).to_bytes(2, "big")


class CrcTests(unittest.TestCase):
    def test_check_value(self) -> None:
        self.assertEqual(payload.crc16_ccitt_false(b"123456789"), 0x29B1)


class DevEuiTests(unittest.TestCase):
    def test_derived_from_mac(self) -> None:
        self.assertEqual(
            payload.dev_eui_from_mac("30:76:F5:F4:18:7A"), "3076f5fffef4187a"
        )
        self.assertEqual(payload.dev_eui_from_mac("3076f5f4187a"), "3076f5fffef4187a")

    def test_header_and_dict_expose_dev_eui(self) -> None:
        frame = payload.decode_frame(golden(TEMPERATURE_HEX))
        self.assertEqual(frame.header.dev_eui, "3076f5fffef4187a")
        self.assertEqual(frame.header.as_dict()["dev_eui"], "3076f5fffef4187a")


class TemperatureTests(unittest.TestCase):
    def test_decode_golden(self) -> None:
        frame = payload.decode_frame(golden(TEMPERATURE_HEX))
        self.assertIsInstance(frame, payload.TemperatureFrame)
        self.assertEqual(len(golden(TEMPERATURE_HEX)), 32)
        self.assertEqual(frame.header.type_name, "temperature")
        self.assertEqual(frame.header.device_id, "3076f5f4187a")
        self.assertEqual(frame.header.sequence_number, 42)
        self.assertEqual(frame.header.timestamp, 1795341600000)
        self.assertEqual(frame.header.uptime_ms, 200000)
        self.assertTrue(frame.header.time_valid)
        self.assertTrue(frame.header.data_valid)
        self.assertAlmostEqual(frame.ambient_c, 23.45, places=2)
        self.assertAlmostEqual(frame.object_c, 36.72, places=2)
        self.assertTrue(frame.ambient_valid)
        self.assertTrue(frame.object_valid)
        self.assertFalse(frame.overflow)
        self.assertEqual(frame.sensor, "mlx90632")
        self.assertAlmostEqual(frame.temperature_c, 36.72, places=2)
        self.assertAlmostEqual(frame.as_dict()["temperature_c"], 36.72, places=2)

    def test_ntc_normalization(self) -> None:
        encoded = payload.encode_temperature(
            "30:76:F5:F4:18:7A", 43, 1795341600000, 200000, 23.45, None
        )
        frame = payload.decode_frame(encoded)
        self.assertIsInstance(frame, payload.TemperatureFrame)
        self.assertTrue(frame.ambient_valid)
        self.assertFalse(frame.object_valid)
        self.assertEqual(frame.sensor, "ntc")
        self.assertAlmostEqual(frame.temperature_c, 23.45, places=2)
        self.assertEqual(frame.as_dict()["sensor"], "ntc")

    def test_round_trip(self) -> None:
        frame = payload.decode_frame(golden(TEMPERATURE_HEX))
        self.assertIsInstance(frame, payload.TemperatureFrame)
        header = frame.header
        encoded = payload.encode_temperature(
            header.device_id,
            header.sequence_number,
            header.timestamp,
            header.uptime_ms,
            frame.ambient_c,
            frame.object_c,
            sensor_status=frame.sensor_status,
            flags=header.flags,
        )
        self.assertEqual(encoded, golden(TEMPERATURE_HEX))

    def test_invalid_reading(self) -> None:
        frame = payload.decode_frame(golden(TEMPERATURE_HEX))
        self.assertIsInstance(frame, payload.TemperatureFrame)
        encoded = payload.encode_temperature(
            "30:76:F5:F4:18:7A", 1, 0, 10, None, 31.2
        )
        decoded = payload.decode_frame(encoded)
        self.assertIsInstance(decoded, payload.TemperatureFrame)
        self.assertEqual(decoded.ambient_c, 0.0)
        self.assertFalse(decoded.ambient_valid)
        self.assertTrue(decoded.object_valid)
        self.assertFalse(decoded.header.time_valid)


class StatusTests(unittest.TestCase):
    def test_decode_golden(self) -> None:
        frame = payload.decode_frame(golden(STATUS_HEX))
        self.assertIsInstance(frame, payload.StatusFrame)
        self.assertEqual(len(golden(STATUS_HEX)), 37)
        self.assertEqual(frame.header.type_name, "status")
        self.assertEqual(frame.header.sequence_number, 7)
        self.assertTrue(frame.header.data_valid)
        self.assertEqual(frame.led_state, 2)
        self.assertEqual(payload.LED_STATES[frame.led_state], "beacon")
        self.assertEqual(frame.flashes_total, 5)
        self.assertEqual(frame.flashes_remaining, 3)
        self.assertTrue(frame.beacon_active)
        self.assertFalse(frame.campaign_running)
        self.assertEqual(frame.last_command, 1)
        self.assertEqual(payload.LAST_COMMANDS[frame.last_command], "led_beacon")
        self.assertEqual(frame.last_result, 0)
        self.assertEqual(frame.battery_mv, 4012)
        self.assertFalse(frame.battery_valid)
        self.assertEqual(frame.error_code, 0)

    def test_round_trip(self) -> None:
        frame = payload.decode_frame(golden(STATUS_HEX))
        self.assertIsInstance(frame, payload.StatusFrame)
        header = frame.header
        encoded = payload.encode_status(
            header.device_id,
            header.sequence_number,
            header.timestamp,
            header.uptime_ms,
            frame.led_state,
            frame.beacon_flags,
            frame.flashes_total,
            frame.flashes_remaining,
            frame.last_command,
            frame.last_result,
            battery_mv=frame.battery_mv,
            error_code=frame.error_code,
            flags=header.flags,
        )
        self.assertEqual(encoded, golden(STATUS_HEX))


class WeightTests(unittest.TestCase):
    def test_decode_golden(self) -> None:
        frame = payload.decode_frame(golden(WEIGHT_HEX))
        self.assertIsInstance(frame, payload.WeightFrame)
        self.assertEqual(len(golden(WEIGHT_HEX)), 36)
        self.assertEqual(frame.header.type_name, "weight")
        self.assertEqual(frame.header.sequence_number, 9)
        self.assertEqual(frame.header.uptime_ms, 300000)
        self.assertEqual(frame.weight_g, 48750)
        self.assertEqual(frame.raw_counts, 1234567)
        self.assertTrue(frame.stable)
        self.assertTrue(frame.calibrated)
        self.assertFalse(frame.overload)
        self.assertAlmostEqual(frame.as_dict()["weight_kg"], 48.75, places=3)
        self.assertTrue(frame.header.time_valid)
        self.assertTrue(frame.header.data_valid)

    def test_round_trip(self) -> None:
        frame = payload.decode_frame(golden(WEIGHT_HEX))
        self.assertIsInstance(frame, payload.WeightFrame)
        header = frame.header
        encoded = payload.encode_weight(
            header.device_id,
            header.sequence_number,
            header.timestamp,
            header.uptime_ms,
            frame.weight_g,
            frame.raw_counts,
            frame.status,
            flags=header.flags,
        )
        self.assertEqual(encoded, golden(WEIGHT_HEX))

    def test_uncalibrated_and_not_stable(self) -> None:
        encoded = payload.encode_weight(
            "3076f5f4187a", 1, 0, 10, -125, 7, 0
        )
        frame = payload.decode_frame(encoded)
        self.assertIsInstance(frame, payload.WeightFrame)
        self.assertEqual(frame.weight_g, -125)
        self.assertFalse(frame.stable)
        self.assertFalse(frame.calibrated)
        self.assertFalse(frame.header.data_valid)
        self.assertFalse(frame.header.time_valid)


class ImuTests(unittest.TestCase):
    def test_decode_golden(self) -> None:
        frame = payload.decode_frame(golden(IMU_HEX))
        self.assertIsInstance(frame, payload.ImuFrame)
        self.assertEqual(len(golden(IMU_HEX)), 234)
        self.assertEqual(frame.header.type_name, "imu")
        self.assertEqual(frame.header.sequence_number, 1234)
        self.assertTrue(frame.header.data_valid)
        self.assertFalse(frame.header.partial_batch)
        self.assertEqual(frame.tick, 5000)
        self.assertEqual(frame.tick_ms, 200000)
        self.assertEqual(len(frame.rows), 17)
        self.assertEqual(
            (frame.rows[0].ax, frame.rows[0].ay, frame.rows[0].az),
            (0, 0, 19255),
        )
        self.assertEqual(
            (frame.rows[0].gx, frame.rows[0].gy, frame.rows[0].gz),
            (0, 0, 1102),
        )
        self.assertAlmostEqual(frame.rows[0].az_g, 1.1752, places=3)
        self.assertEqual(frame.row_tick(0), 5000 - 16)
        self.assertEqual(frame.row_tick(16), 5000)

    def test_round_trip(self) -> None:
        frame = payload.decode_frame(golden(IMU_HEX))
        self.assertIsInstance(frame, payload.ImuFrame)
        header = frame.header
        encoded = payload.encode_imu(
            header.device_id,
            header.sequence_number,
            header.timestamp,
            header.uptime_ms,
            frame.tick,
            frame.rows,
            flags=header.flags,
        )
        self.assertEqual(encoded, golden(IMU_HEX))

    def test_partial_batch_flag(self) -> None:
        encoded = payload.encode_imu(
            "3076f5f4187a", 3, 0, 100, 9, [(0, 0, 16384, 0, 0, 0)]
        )
        frame = payload.decode_frame(encoded)
        self.assertIsInstance(frame, payload.ImuFrame)
        self.assertTrue(frame.header.partial_batch)
        self.assertEqual(len(frame.rows), 1)

    def test_derived_units(self) -> None:
        row = payload.decode_frame(golden(IMU_HEX)).rows[0]
        data = row.as_dict()
        self.assertAlmostEqual(data["az_ms2"], row.az_g * 9.80665, places=5)
        self.assertAlmostEqual(data["ax_ms2"], 0.0, places=5)


class ErrorTests(unittest.TestCase):
    def test_bad_crc(self) -> None:
        data = bytearray(golden(TEMPERATURE_HEX))
        data[26] ^= 0xFF
        with self.assertRaises(payload.PayloadError):
            payload.decode_frame(bytes(data))

    def test_bad_version(self) -> None:
        data = bytearray(golden(TEMPERATURE_HEX))
        data[1] = 2
        with self.assertRaises(payload.PayloadError) as context:
            payload.decode_frame(bytes(data))
        self.assertIn("version", str(context.exception))

    def test_unknown_type(self) -> None:
        data = bytearray(golden(TEMPERATURE_HEX))
        data[2] = 9
        with self.assertRaises(payload.PayloadError) as context:
            payload.decode_frame(with_crc(bytes(data)))
        self.assertIn("type", str(context.exception))

    def test_truncated(self) -> None:
        with self.assertRaises(payload.PayloadError):
            payload.decode_frame(golden(TEMPERATURE_HEX)[:-1])


class StreamTests(unittest.TestCase):
    def test_truncated_stream_then_complete(self) -> None:
        data = golden(TEMPERATURE_HEX)
        stream = payload.FrameStream()
        self.assertEqual(stream.feed(data[:20]), [])
        frames = stream.feed(data[20:])
        self.assertEqual(len(frames), 1)
        self.assertIsInstance(frames[0], payload.TemperatureFrame)

    def test_resync_after_garbage(self) -> None:
        stream = payload.FrameStream()
        frames = stream.feed(b"\x00\x11\x22" + golden(TEMPERATURE_HEX) + golden(STATUS_HEX))
        self.assertEqual(len(frames), 2)
        self.assertIsInstance(frames[0], payload.TemperatureFrame)
        self.assertIsInstance(frames[1], payload.StatusFrame)

    def test_crc_error_is_counted_once(self) -> None:
        bad = bytearray(golden(TEMPERATURE_HEX))
        bad[-1] ^= 0xFF
        stream = payload.FrameStream()
        frames = stream.feed_raw(bytes(bad) + golden(STATUS_HEX))
        self.assertEqual(len(frames), 1)
        self.assertEqual(stream.crc_errors, 1)
        self.assertEqual(stream.malformed, 0)
        self.assertIn("bad crc", stream.last_error or "")

    def test_malformed_frame_is_counted(self) -> None:
        bad = bytearray(golden(TEMPERATURE_HEX))
        bad[1] = 0x02
        stream = payload.FrameStream()
        frames = stream.feed_raw(bytes(bad) + golden(TEMPERATURE_HEX))
        self.assertEqual(len(frames), 1)
        self.assertEqual(stream.malformed, 1)
        self.assertEqual(stream.crc_errors, 0)

    def test_decode_stream(self) -> None:
        frames = payload.decode_stream(golden(TEMPERATURE_HEX) + golden(STATUS_HEX))
        self.assertEqual(len(frames), 2)


class BleChunkTests(unittest.TestCase):
    def test_reassemble_imu(self) -> None:
        data = golden(IMU_HEX)
        chunks = [bytes([payload.BleChunkReassembler.START]) + data[:180]]
        chunks.append(bytes([payload.BleChunkReassembler.CONTINUE]) + data[180:])
        reassembler = payload.BleChunkReassembler()
        self.assertEqual(reassembler.feed(chunks[0]), [])
        frames = reassembler.feed(chunks[1])
        self.assertEqual(frames, [data])
        self.assertIsInstance(payload.decode_frame(frames[0]), payload.ImuFrame)

    def test_orphan_continuation(self) -> None:
        reassembler = payload.BleChunkReassembler()
        self.assertEqual(reassembler.feed(b"\x02abc"), [])


class LabelTests(unittest.TestCase):
    def test_activity_labels(self) -> None:
        self.assertEqual(payload.activity_label(2), "walking")
        self.assertEqual(payload.activity_label(99), "unknown")


if __name__ == "__main__":
    unittest.main()
