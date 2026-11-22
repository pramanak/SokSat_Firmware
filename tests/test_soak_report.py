#!/usr/bin/env python3
"""Host tests for tools/soak_report.py (FW-09)."""

import base64
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools.soak_report import build_report, collect, format_report  # noqa: E402

COLLAR_EUI = "0080e115069a42b6"
OTHER_EUI = "0080e115069a4301"


def make_payload(counter, marker=0xA5, frame_type=1):
    body = bytes([marker, frame_type, counter & 0xFF, 0x05]) + bytes(10)
    return base64.b64encode(body).decode()


def line(ts, counter, dev_eui=COLLAR_EUI, f_port=2, dr=5, snr=12.0,
         f_cnt=None, marker=0xA5, frame_type=1):
    message = {
        "devEUI": dev_eui,
        "timestamp": ts,
        "fCnt": counter if f_cnt is None else f_cnt,
        "fPort": f_port,
        "data": make_payload(counter, marker, frame_type),
        "data_encode": "base64",
        "rxInfo": [{"loRaSNR": snr, "rssi": -40}],
        "txInfo": {"dr": dr, "frequency": 923200000},
    }
    return "application/soksat/device/%s/rx %s" % (dev_eui, json.dumps(message))


def report_for(lines, dev_eui=COLLAR_EUI):
    return build_report(collect(lines, dev_eui))


class CollectTest(unittest.TestCase):
    def test_parses_uplink_lines(self):
        collected = collect([line(1000, 1), line(1060, 2)])
        self.assertEqual(len(collected["samples"]), 2)
        self.assertEqual(collected["samples"][0]["counter"], 1)
        self.assertEqual(collected["skipped"], 0)

    def test_ignores_ack_port(self):
        collected = collect([line(1000, 1), line(1001, 1, f_port=3)])
        self.assertEqual(len(collected["samples"]), 1)
        self.assertEqual(collected["skipped"], 1)

    def test_ignores_other_devices_when_filtered(self):
        collected = collect([line(1000, 1), line(1001, 2, dev_eui=OTHER_EUI)],
                            COLLAR_EUI)
        self.assertEqual(len(collected["samples"]), 1)
        self.assertEqual(collected["skipped"], 1)

    def test_keeps_other_devices_without_filter(self):
        collected = collect([line(1000, 1), line(1001, 2, dev_eui=OTHER_EUI)])
        self.assertEqual(len(collected["samples"]), 2)

    def test_filters_by_frame_type(self):
        lines = [line(1000, 1), line(1060, 2),
                 line(1120, 9, frame_type=2)]
        collected = collect(lines)
        self.assertEqual(len(collected["samples"]), 2)
        self.assertEqual(collected["skipped"], 1)

    def test_ignores_malformed_and_foreign_payloads(self):
        lines = [
            "garbage",
            line(1000, 1),
            line(1001, 2, marker=0x00),
            line(1002, 3)[:-5] + "{}",  # truncated JSON
        ]
        collected = collect(lines)
        self.assertEqual(len(collected["samples"]), 1)
        self.assertEqual(collected["skipped"], 3)


class ReportTest(unittest.TestCase):
    def test_perfect_run(self):
        report = report_for([line(1000 + 60 * i, i) for i in range(10)])
        self.assertEqual(report["frames"], 10)
        self.assertEqual(report["expected"], 10)
        self.assertEqual(report["reliability_pct"], 100.0)
        self.assertEqual(report["missing"], [])
        self.assertEqual(report["interval_s"]["mean"], 60.0)

    def test_one_lost_frame(self):
        counters = [0, 1, 3, 4, 5]  # 2 never arrived
        report = report_for([line(1000 + 60 * i, c) for i, c in enumerate(counters)])
        self.assertEqual(report["expected"], 6)
        self.assertEqual(report["missing"], [2])
        self.assertEqual(report["received_unique"], 5)
        self.assertAlmostEqual(report["reliability_pct"], 83.33, places=2)

    def test_counter_wraparound(self):
        counters = [254, 255, 0, 1]
        report = report_for([line(1000 + 60 * i, c) for i, c in enumerate(counters)])
        self.assertEqual(report["expected"], 4)
        self.assertEqual(report["missing"], [])
        self.assertEqual(report["reliability_pct"], 100.0)

    def test_duplicates_are_counted_but_not_extra_coverage(self):
        counters = [1, 2, 2, 3]
        report = report_for([line(1000 + 60 * i, c) for i, c in enumerate(counters)])
        self.assertEqual(report["expected"], 3)
        self.assertEqual(report["duplicates"], 1)  # one extra copy of counter 2
        self.assertEqual(report["reliability_pct"], 100.0)

    def test_interval_and_snr_stats(self):
        report = report_for([line(1000, 1, snr=10.0),
                             line(1050, 2, snr=14.0),
                             line(1130, 3, snr=12.0)])
        self.assertEqual(report["interval_s"], {"mean": 65.0, "min": 50,
                                                "max": 80})
        self.assertEqual(report["snr_db"], {"min": 10.0, "avg": 12.0,
                                            "max": 14.0})

    def test_datarate_distribution(self):
        report = report_for([line(1000, 1, dr=3), line(1060, 2, dr=5),
                             line(1120, 3, dr=5)])
        self.assertEqual(report["dr"], {"3": 1, "5": 2})

    def test_empty_log(self):
        report = report_for([])
        self.assertEqual(report["frames"], 0)
        self.assertEqual(report["reliability_pct"], 0.0)

    def test_format_mentions_target_and_json(self):
        report = report_for([line(1000 + 60 * i, i) for i in range(3)])
        text = format_report(report, 95.0)
        self.assertIn("target 95.0 %", text)
        self.assertIn('"reliability_pct": 100.0', text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
