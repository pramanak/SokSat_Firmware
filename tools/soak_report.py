#!/usr/bin/env python3
"""
soak_report.py - uplink reliability report from a captured uplink log (FW-09).

Input is the `mosquitto_sub -v` capture used for the soak test, e.g.

    mosquitto_sub -t 'application/soksat/device/+/rx' -v > soak.log
    python3 tools/soak_report.py soak.log --collar 0080e115069a42b6

Reliability is measured on one frame stream at a time: every collar frame
carries a type byte (payload byte 1) and a per-type application counter
(payload byte 2), so a gap in that counter is a frame the network server never
published.  Command ACKs on fPort 3 are ignored, and so are other devices,
other frame types and malformed lines.

The script exits with status 1 when the measured reliability is below
--min-reliability (default 95 %, the Day 6 acceptance target).
"""

import argparse
import base64
import binascii
import json
import sys
from typing import Dict, List, Optional

try:
    from tools.decode_payload import is_collar_frame
except ImportError:  # running from inside tools/
    from decode_payload import is_collar_frame

COLLAR_PORT = 2
FRAME_TYPES = {"temp": 1, "motion": 2, "activity": 3, "status": 4}
DEFAULT_FRAME_TYPE = "temp"
DEFAULT_MIN_RELIABILITY_PCT = 95.0


def _decode_payload(message: dict) -> Optional[bytes]:
    raw = message.get("data")
    if not isinstance(raw, str):
        return None
    try:
        return base64.b64decode(raw, validate=True)
    except (binascii.Error, ValueError):
        return None


def _counters(first: int, last: int) -> int:
    """Number of distinct counter values in [first, last] modulo 256."""
    return ((last - first) % 256) + 1


def collect(lines, dev_eui: Optional[str] = None,
            frame_type: str = DEFAULT_FRAME_TYPE) -> Dict:
    """
    Parse log lines into soak samples for one frame type.

    Returns a dict with the samples (timestamp, counter, fCnt, dr, snr) in
    arrival order plus the number of skipped lines.
    """
    wanted = FRAME_TYPES[frame_type]
    samples: List[dict] = []
    skipped = 0

    for line in lines:
        line = line.strip()
        if not line:
            continue
        if line.startswith("application/"):
            _topic, _, payload = line.partition(" ")
            line = payload
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            skipped += 1
            continue
        if not isinstance(message, dict):
            skipped += 1
            continue

        message_eui = str(message.get("devEUI", "")).lower()
        if dev_eui is not None and message_eui != dev_eui.lower():
            skipped += 1
            continue
        if int(message.get("fPort", 0)) != COLLAR_PORT:
            skipped += 1
            continue

        payload = _decode_payload(message)
        if payload is None or not is_collar_frame(payload):
            skipped += 1
            continue
        if payload[1] != wanted:
            skipped += 1
            continue

        rx_info = (message.get("rxInfo") or [{}])[0] or {}
        tx_info = message.get("txInfo") or {}
        samples.append({
            "timestamp": int(message.get("timestamp", 0)),
            "counter": payload[2],
            "fCnt": int(message.get("fCnt", 0)),
            "dr": tx_info.get("dr"),
            "snr": rx_info.get("loRaSNR"),
            "devEUI": message_eui,
        })

    return {"samples": samples, "skipped": skipped}


def build_report(collected: Dict) -> Dict:
    """Compute the reliability figures for the collected samples."""
    samples = collected["samples"]
    report: Dict = {
        "frames": len(samples),
        "skipped_lines": collected["skipped"],
        "devEUI": samples[0]["devEUI"] if samples else None,
    }
    if not samples:
        report.update({"expected": 0, "missing": [], "duplicates": 0,
                       "reliability_pct": 0.0})
        return report

    first = samples[0]["counter"]
    last = samples[-1]["counter"]
    expected = _counters(first, last)
    expected_sequence = [(first + offset) % 256 for offset in range(expected)]

    seen = set()
    duplicates = 0
    for sample in samples:
        if sample["counter"] in seen:
            duplicates += 1
            continue
        seen.add(sample["counter"])

    missing = [value for value in expected_sequence if value not in seen]
    received = expected - len(missing)

    intervals = [b["timestamp"] - a["timestamp"]
                 for a, b in zip(samples, samples[1:])]

    snrs = [s["snr"] for s in samples if isinstance(s["snr"], (int, float))]
    drs: Dict[str, int] = {}
    for sample in samples:
        key = str(sample["dr"])
        drs[key] = drs.get(key, 0) + 1

    reliability = (100.0 * received / expected) if expected else 0.0

    report.update({
        "first_timestamp": samples[0]["timestamp"],
        "last_timestamp": samples[-1]["timestamp"],
        "span_s": samples[-1]["timestamp"] - samples[0]["timestamp"],
        "first_counter": first,
        "last_counter": last,
        "expected": expected,
        "received_unique": received,
        "missing": missing,
        "duplicates": duplicates,
        "reliability_pct": round(reliability, 2),
        "interval_s": {
            "mean": round(sum(intervals) / len(intervals), 1) if intervals else None,
            "min": min(intervals) if intervals else None,
            "max": max(intervals) if intervals else None,
        },
        "dr": drs,
        "snr_db": {
            "min": min(snrs) if snrs else None,
            "avg": round(sum(snrs) / len(snrs), 1) if snrs else None,
            "max": max(snrs) if snrs else None,
        },
    })
    return report


def format_report(report: Dict, min_reliability_pct: float) -> str:
    """Human-readable summary followed by the JSON report."""
    lines = [
        f"device             {report.get('devEUI')}",
        f"frames             {report['frames']} "
        f"(expected {report.get('expected', 0)}, duplicates {report.get('duplicates', 0)})",
        f"reliability        {report.get('reliability_pct', 0.0)} % "
        f"(target {min_reliability_pct} %)",
    ]
    if report.get("missing"):
        lines.append(f"missing counters   {report['missing']}")
    interval = report.get("interval_s") or {}
    if interval.get("mean") is not None:
        lines.append(f"interval (s)       mean {interval['mean']} "
                     f"min {interval['min']} max {interval['max']}")
    if report.get("span_s") is not None:
        lines.append(f"span               {report['span_s']} s")
    if report.get("dr"):
        lines.append(f"datarate           {report['dr']}")
    snr = report.get("snr_db") or {}
    if snr.get("avg") is not None:
        lines.append(f"snr (dB)           min {snr['min']} avg {snr['avg']} max {snr['max']}")
    lines.append(json.dumps(report, sort_keys=True))
    return "\n".join(lines)


def main(argv: Optional[list] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Report uplink reliability from a captured uplink log")
    parser.add_argument("log", nargs="?", default="-",
                        help="mosquitto_sub -v capture, or - for stdin")
    parser.add_argument("--collar", default=None,
                        help="only count this DevEUI (all devices by default)")
    parser.add_argument("--type", default=DEFAULT_FRAME_TYPE,
                        choices=sorted(FRAME_TYPES),
                        help="frame stream to measure (default temp)")
    parser.add_argument("--min-reliability", type=float,
                        default=DEFAULT_MIN_RELIABILITY_PCT,
                        help=f"acceptance threshold in percent "
                             f"(default {DEFAULT_MIN_RELIABILITY_PCT})")
    parser.add_argument("--json", action="store_true",
                        help="print only the JSON report")
    args = parser.parse_args(argv)

    stream = sys.stdin if args.log == "-" else open(args.log, "r", encoding="utf-8")
    with stream:
        collected = collect(stream, args.collar, args.type)

    report = build_report(collected)
    if args.json:
        print(json.dumps(report, sort_keys=True))
    else:
        print(format_report(report, args.min_reliability))

    return 0 if report["reliability_pct"] >= args.min_reliability else 1


if __name__ == "__main__":
    sys.exit(main())
