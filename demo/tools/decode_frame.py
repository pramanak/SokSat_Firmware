#!/usr/bin/env python3
"""Decode Human Demo telemetry frames (COM-01) to JSON.

Examples:
    python demo/tools/decode_frame.py "a5 01 02 01 30 76 f5 f4 18 7a ..."
    python demo/tools/decode_frame.py 0xA5 0x01 0x02 ...
    type capture.hex | python demo/tools/decode_frame.py --stream
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))

from app.payload import PayloadError, decode_stream, frame_to_dict  # noqa: E402


def parse_hex(text: str) -> bytes:
    cleaned = text.replace("0x", " ").replace("0X", " ")
    for separator in (",", ":", "-", "|"):
        cleaned = cleaned.replace(separator, " ")
    try:
        return bytes.fromhex(cleaned)
    except ValueError as exc:
        raise SystemExit(f"invalid hex input: {exc}") from exc


def main() -> int:
    parser = argparse.ArgumentParser(description="Decode COM-01 telemetry frames")
    parser.add_argument("hex", nargs="*", help="frame bytes as hex (spaces optional)")
    parser.add_argument(
        "--stream",
        action="store_true",
        help="read a hex stream from stdin and decode every complete frame",
    )
    args = parser.parse_args()

    text = " ".join(args.hex) if args.hex else sys.stdin.read()
    data = parse_hex(text)
    if not data:
        parser.error("no input bytes")

    try:
        frames = decode_stream(data)
    except PayloadError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if not frames:
        print("error: no complete frame found", file=sys.stderr)
        return 1

    output = [frame_to_dict(frame) for frame in frames]
    print(json.dumps(output[0] if len(output) == 1 else output, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
