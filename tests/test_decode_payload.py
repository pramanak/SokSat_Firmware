#!/usr/bin/env python3
"""
Host test for the backend payload decoder.

Run:
    python3 tests/test_decode_payload.py
"""

import base64
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))

from decode_payload import (  # noqa: E402
    DecodeError,
    decode,
    decode_base64,
    decode_hex,
    frame_layout,
    is_collar_frame,
    line_protocol,
    records,
)

TIMESTAMP = 0x6AFC41C0  # 2026-11-17 12:00:00 UTC

TEMP_FRAME = bytes.fromhex("A5010505" "6AFC41C0" "09E6FB2E0F34")
TEMP_FRAME_NO_TEMP = bytes.fromhex("A5010501" "6AFC41C0" "09E6FB2E0F34")

# type 7, timestamp, tick 0x1234, two rows:
#   (1, -1, 16384, 131, -131, 0) and (0, ..., 131)
MOTION_FRAME = bytes.fromhex(
    "A50207" "6AFC41C0" "1234"
    "0001FFFF40000083FF7D0000"
    "000000000000000000000083"
)

ACTIVITY_FRAME = bytes.fromhex("A5030303" "6AFC41C0" "3C2A04D20705")
ACTIVITY_FRAME_NO_IMU = bytes.fromhex("A5030301" "6AFC41C0" "3C2A04D20705")

STATUS_FRAME = bytes.fromhex("A5040909" "6AFC41C0" "04D2A9F4" "00030245")


def full_motion_frame():
    """A 213-byte frame with 17 zero rows."""
    header = bytes.fromhex("A50200" "6AFC41C0" "0001")
    return header + bytes(12 * 17)


def main() -> int:
    checks = 0

    def check(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError(message)

    # --- temperature -----------------------------------------------------
    temp = decode(TEMP_FRAME)
    check(temp["layout"] == "temperature", "temp layout")
    check(temp["counter"] == 5, "temp counter")
    check(temp["timestamp"] == TIMESTAMP, "temp timestamp")
    check(temp["flags"] == 0x05, "temp flags")
    check(temp["temp_amb_c"] == 25.34, f"ambient {temp['temp_amb_c']}")
    check(temp["temp_obj_c"] == -12.34, f"object {temp['temp_obj_c']}")
    check(temp["battery_mv"] == 3892, "battery")

    no_temp = decode(TEMP_FRAME_NO_TEMP)
    check(no_temp["flags"] == 0x01, "failed temp flags")
    check(no_temp["temp_amb_c"] is None, "failed ambient is null")
    check(no_temp["temp_obj_c"] is None, "failed object is null")
    check(no_temp["battery_mv"] == 3892, "battery survives a failed read")

    check(decode_hex("A5 01 05 05 6AFC41C0 09E6 FB2E 0F34") == temp,
          "temp hex with whitespace")
    check(decode_base64(base64.b64encode(TEMP_FRAME).decode()) == temp,
          "temp base64")

    # --- motion ----------------------------------------------------------
    motion = decode(MOTION_FRAME)
    check(motion["layout"] == "motion", "motion layout")
    check(motion["counter"] == 7, "motion counter")
    check(motion["timestamp"] == TIMESTAMP, "motion timestamp")
    check(motion["tick"] == 0x1234, "motion tick")
    check(motion["payload_hex"] == MOTION_FRAME.hex(), "motion payload hex")
    check(len(motion["rows"]) == 2, "motion row count")

    first, last = motion["rows"]
    check(first["tick"] == 0x1234 - 1, "oldest row tick")
    check(last["tick"] == 0x1234, "newest row carries the tick")
    check(set(first) == {"tick", "ax_g", "ay_g", "az_g",
                         "gx_dps", "gy_dps", "gz_dps"},
          "motion row carries units only")
    check(first["ax_g"] == 0.000061, "motion accel x in g")
    check(first["ay_g"] == -0.000061, "motion accel signed")
    check(first["az_g"] == 1.0, "motion accel z scaling")
    check(first["gx_dps"] == 1.0 and first["gy_dps"] == -1.0,
          "motion gyro scaling")
    check(last["gz_dps"] == 1.0, "motion last row gyro z")
    check(all(isinstance(first[key], float)
              for key in first if key != "tick"), "motion values are floats")

    raw = decode(MOTION_FRAME, include_raw=True)["rows"][0]["raw"]
    check(raw == {"ax": 1, "ay": -1, "az": 16384,
                  "gx": 131, "gy": -131, "gz": 0}, "raw counts on request")

    # Tick arithmetic wraps modulo 65536.
    wrap = bytes.fromhex("A50200" "00000000" "0001") + bytes(12 * 3)
    rows = decode(wrap)["rows"]
    check([row["tick"] for row in rows] == [65535, 0, 1], "tick wrap")

    # A full batch is 213 bytes and decodes to 17 rows.
    full = full_motion_frame()
    check(len(full) == 213, "full batch size")
    decoded_full = decode(full)
    check(len(decoded_full["rows"]) == 17, "full batch row count")
    check(decoded_full["rows"][-1]["tick"] == 1, "full batch newest tick")
    check(decoded_full["rows"][0]["tick"] == (1 - 16) % 65536,
          "full batch oldest tick")

    # --- activity --------------------------------------------------------
    activity = decode(ACTIVITY_FRAME)
    check(activity["layout"] == "activity", "activity layout")
    check(activity["counter"] == 3, "activity counter")
    check(activity["flags"] == 0x03, "activity flags")
    check(activity["head_down_pct"] == 60, "activity head down")
    check(activity["activity_index"] == 42, "activity index")
    check(activity["steps"] == 1234, "activity steps")
    check(activity["bouts"] == 7, "activity bouts")
    check(activity["vibration_mg"] == 40, "activity vibration")

    no_imu = decode(ACTIVITY_FRAME_NO_IMU)
    check(no_imu["flags"] == 0x01, "activity no-imu flags")
    for key in ("head_down_pct", "activity_index", "steps", "bouts",
                "vibration_mg"):
        check(no_imu[key] is None, f"{key} is null without IMU")

    # --- status ----------------------------------------------------------
    status = decode(STATUS_FRAME)
    check(status["layout"] == "status", "status layout")
    check(status["counter"] == 9, "status counter")
    check(status["flags"] == 0x09, "status flags")
    check(status["uptime_min"] == 1234, "status uptime")
    check(status["rssi_dbm"] == -87, "status rssi signed")
    check(status["snr_db"] == -3.0, "status snr quarter-dB")
    check(status["samples_dropped"] == 3, "status dropped")
    check(status["tx_retries"] == 2, "status retries")
    check(status["state"] == 1, "status power state")
    check(status["backlog"] == 17, "status backlog depth")

    # --- classification --------------------------------------------------
    for frame, name in ((TEMP_FRAME, "temperature"), (MOTION_FRAME, "motion"),
                        (ACTIVITY_FRAME, "activity"),
                        (STATUS_FRAME, "status")):
        check(is_collar_frame(frame) is True, f"{name} not recognised")
        check(frame_layout(frame) == name, f"{name} layout name")

    check(is_collar_frame(b"") is False, "empty frame accepted")
    check(is_collar_frame(TEMP_FRAME[:13]) is False, "truncated temp accepted")
    check(is_collar_frame(TEMP_FRAME + b"\x00") is False, "15-byte temp accepted")
    check(is_collar_frame(MOTION_FRAME[:32]) is False,
          "misaligned motion accepted")
    check(is_collar_frame(MOTION_FRAME + b"\x00") is False,
          "misaligned motion + 1 accepted")

    bad_type = bytearray(TEMP_FRAME)
    bad_type[1] = 0x09
    check(is_collar_frame(bytes(bad_type)) is False, "unknown type accepted")

    bad_marker = bytearray(TEMP_FRAME)
    bad_marker[0] = 0x00
    check(is_collar_frame(bytes(bad_marker)) is False, "bad marker accepted")

    # 9 + 12 * 18 = 225 bytes: well formed but too many rows.
    too_many = bytes.fromhex("A5020000000000000000") + bytes(12 * 18)
    check(is_collar_frame(too_many) is False, "18-row frame accepted")

    for bad in (b"", b"\xA5", TEMP_FRAME[:13], TEMP_FRAME + b"\x00",
                MOTION_FRAME[:32], bytes(bad_type), bytes(bad_marker),
                too_many):
        try:
            decode(bad)
        except DecodeError:
            checks += 1
        else:
            raise AssertionError(f"expected DecodeError for {bad!r}")

    # --- Influx schema ---------------------------------------------------
    dev_eui = "0080E115069A42B6"
    points = records(MOTION_FRAME, dev_eui, "gw-1", "SF7")
    check(len(points) == 2, "motion: one point per row")
    check(points[0]["tags"] == {"dev_eui": dev_eui, "type": "motion",
                                "gateway_id": "gw-1", "data_rate": "SF7"},
          "motion tags")
    check(points[-1]["time_ns"] == TIMESTAMP * 10**9, "newest row time")
    check(points[0]["time_ns"] == int(round((TIMESTAMP - 0.04) * 1e9)),
          "oldest row time from tick offset")
    check(set(points[0]["fields"]) == {"ax_g", "ay_g", "az_g", "gx_dps",
                                       "gy_dps", "gz_dps", "tick",
                                       "counter", "payload_hex"},
          "motion point fields")
    check(all(isinstance(tag, str) for tag in points[0]["tags"].values()),
          "tags are strings")

    lines = line_protocol(MOTION_FRAME, dev_eui, "gw-1", "SF7")
    check(len(lines) == 2, "motion line protocol rows")
    check(lines[0].startswith(
        "lora_rx,dev_eui=0080E115069A42B6,type=motion,"
        "gateway_id=gw-1,data_rate=SF7 "), "line protocol tags")
    check("payload_hex=" in lines[0], "line protocol payload hex")

    temp_points = records(TEMP_FRAME, dev_eui)
    check(len(temp_points) == 1, "temperature: one point")
    check(temp_points[0]["tags"] == {"dev_eui": dev_eui,
                                     "type": "temperature"}, "temp tags")

    failed = records(TEMP_FRAME_NO_TEMP, dev_eui)[0]["fields"]
    check("temp_amb_c" not in failed, "null temp field is omitted")
    check(failed["battery_mv"] == 3892, "battery kept in failed temp point")

    # --- no NaN anywhere ------------------------------------------------
    for frame in (TEMP_FRAME, TEMP_FRAME_NO_TEMP, MOTION_FRAME,
                  ACTIVITY_FRAME, ACTIVITY_FRAME_NO_IMU, STATUS_FRAME):
        # allow_nan=False raises if any value is NaN or Infinity.
        text = json.dumps(decode(frame, include_raw=True), allow_nan=False)
        check("NaN" not in text, "decoder emitted NaN")
        checks += 1

    print(f"PASS: {checks} decoder checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
