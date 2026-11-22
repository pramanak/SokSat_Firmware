#!/usr/bin/env python3
"""Host tests for tools/gateway_matching.py (FW-08)."""

import base64
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools.gateway_matching import (  # noqa: E402
    COLLAR_PORT,
    STATION_LABEL,
    Correlator,
    CorrelationError,
    decode_station,
    normalise_packet_forwarder,
    normalise_uplink,
    parse_packet_forwarder,
    parse_topic,
)

COLLAR_EUI = "0080e115069a42b6"
STATION_EUI = "0080e115069a4301"
COLLAR_HEX = "a50103056afab8000b010b010ce6"
STATION_HEX = "a5070b020b0300c4f8a245d40d00"


def uplink(dev_eui, hex_payload, timestamp, f_cnt=1, f_port=COLLAR_PORT,
           snr=12.5, rssi=-41, dr=5, freq=923200000):
    return {
        "devEUI": dev_eui,
        "fCnt": f_cnt,
        "fPort": f_port,
        "timestamp": timestamp,
        "data": base64.b64encode(bytes.fromhex(hex_payload)).decode(),
        "data_encode": "base64",
        "rxInfo": [{"gatewayID": "ac1f09fffe217c99", "loRaSNR": snr, "rssi": rssi}],
        "txInfo": {"frequency": freq, "dr": dr},
    }


class ParseTopicTest(unittest.TestCase):
    def test_uplink_topic(self):
        self.assertEqual(parse_topic("application/soksat/device/0080E115069A42B6/rx"),
                         ("soksat", "0080E115069A42B6"))

    def test_rejects_other_topics(self):
        for topic in ("application/soksat/device/x/tx",
                      "soksat/device/x/rx",
                      "application/soksat/rx",
                      ""):
            self.assertIsNone(parse_topic(topic), topic)


class NormaliseTest(unittest.TestCase):
    def test_collar_frame_decodes_telemetry(self):
        frame = normalise_uplink(uplink(COLLAR_EUI, COLLAR_HEX, 1000), COLLAR_EUI)
        self.assertEqual(frame["devEUI"], COLLAR_EUI)
        self.assertEqual(frame["payload_len"], 14)
        self.assertEqual(frame["decoded"]["layout"], "collar")
        fields = frame["decoded"]["fields"]
        self.assertAlmostEqual(fields["temp_amb_c"], 28.17, places=2)
        self.assertEqual(fields["battery_mv"], 3302)
        self.assertEqual(frame["rx"], {"snr": 12.5, "rssi": -41, "dr": 5,
                                       "frequency": 923200000})

    def test_unknown_station_layout_keeps_raw_bytes(self):
        frame = normalise_uplink(uplink(STATION_EUI, "0102030405", 1000), COLLAR_EUI)
        self.assertEqual(frame["decoded"], {"layout": "raw", "raw": "0102030405"})

    def test_custom_station_decoder(self):
        def decoder(payload):
            return {"layout": "test", "weight_kg": int.from_bytes(payload, "big")}

        frame = normalise_uplink(uplink(STATION_EUI, "0000000a", 1000), COLLAR_EUI, decoder)
        self.assertEqual(frame["decoded"]["weight_kg"], 10)

    def test_default_station_decoder_tries_collar_layout(self):
        self.assertEqual(decode_station(bytes.fromhex(COLLAR_HEX))["layout"], "collar")

    def test_missing_fields_raise(self):
        with self.assertRaises(CorrelationError):
            normalise_uplink({"devEUI": COLLAR_EUI}, COLLAR_EUI)

    def test_bad_base64_raises(self):
        message = uplink(COLLAR_EUI, COLLAR_HEX, 1000)
        message["data"] = "not base64!!"
        with self.assertRaises(CorrelationError):
            normalise_uplink(message, COLLAR_EUI)


class CorrelatorTest(unittest.TestCase):
    def setUp(self):
        self.correlator = Correlator(COLLAR_EUI, window_s=120)

    def feed(self, dev_eui, timestamp, f_cnt=1):
        return self.correlator.ingest(
            normalise_uplink(uplink(dev_eui, COLLAR_HEX, timestamp, f_cnt=f_cnt),
                             COLLAR_EUI))

    def test_station_after_collar_pairs(self):
        self.assertEqual(self.feed(COLLAR_EUI, 1000), [])
        records = self.feed(STATION_EUI, 1030, f_cnt=7)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertTrue(record["paired"])
        self.assertEqual(record["delta_s"], 30)
        self.assertEqual(record["collar"]["devEUI"], COLLAR_EUI)
        self.assertEqual(record["station"]["devEUI"], STATION_EUI)
        self.assertEqual(record["station"]["fCnt"], 7)
        self.assertEqual(record["timestamp"], 1030)

    def test_station_before_collar_still_pairs(self):
        self.assertEqual(self.feed(STATION_EUI, 1000), [])
        records = self.feed(COLLAR_EUI, 1040)
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["delta_s"], 40)
        self.assertEqual(records[0]["timestamp"], 1040)

    def test_outside_window_does_not_pair(self):
        self.feed(COLLAR_EUI, 1000)
        self.assertEqual(self.feed(STATION_EUI, 1201), [])

    def test_window_boundary_pairs(self):
        self.feed(COLLAR_EUI, 1000)
        self.assertEqual(len(self.feed(STATION_EUI, 1120)), 1)

    def test_station_frame_is_correlated_once(self):
        self.feed(STATION_EUI, 1000)
        first = self.feed(COLLAR_EUI, 1010)
        second = self.feed(COLLAR_EUI, 1030)
        self.assertEqual(len(first), 1)
        self.assertEqual(second, [])

    def test_each_station_pairs_with_its_own_collar_frame(self):
        self.feed(COLLAR_EUI, 1000)
        self.feed(STATION_EUI, 1010)
        self.feed(COLLAR_EUI, 1100)
        records = self.feed(STATION_EUI, 1110)
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["collar"]["timestamp"], 1100)

    def test_two_stations_pair_with_one_collar_frame(self):
        self.feed(COLLAR_EUI, 1000)
        self.assertEqual(len(self.feed(STATION_EUI, 1010)), 1)
        self.assertEqual(len(self.feed("0080e115069a4302", 1020)), 1)

    def test_unpaired_station_is_reported_when_requested(self):
        correlator = Correlator(COLLAR_EUI, window_s=60, emit_unpaired=True)
        frame = normalise_uplink(uplink(STATION_EUI, COLLAR_HEX, 5000), COLLAR_EUI)
        records = correlator.ingest(frame)
        self.assertEqual(len(records), 1)
        self.assertFalse(records[0]["paired"])
        self.assertIsNone(records[0]["collar"])
        self.assertEqual(records[0]["station"]["devEUI"], STATION_EUI)

    def test_collar_dev_eui_is_case_insensitive(self):
        correlator = Correlator(COLLAR_EUI.upper(), window_s=60)
        correlator.ingest(normalise_uplink(
            uplink(COLLAR_EUI, COLLAR_HEX, 1000), COLLAR_EUI))
        records = correlator.ingest(normalise_uplink(
            uplink(STATION_EUI, COLLAR_HEX, 1010), COLLAR_EUI))
        self.assertEqual(len(records), 1)

    def test_record_schema_is_stable(self):
        self.feed(COLLAR_EUI, 1000)
        record = self.feed(STATION_EUI, 1010)[0]
        self.assertEqual(set(record),
                         {"schema", "type", "paired", "timestamp", "delta_s",
                          "window_s", "collar", "station"})
        self.assertEqual(record["schema"], 1)
        self.assertEqual(record["type"], "soksat.correlation")
        self.assertEqual(set(record["collar"]),
                         {"devEUI", "fCnt", "timestamp", "decoded", "rx"})
        json.dumps(record)  # must be serialisable

    def test_bad_window_rejected(self):
        with self.assertRaises(ValueError):
            Correlator(COLLAR_EUI, window_s=0)


class PacketForwarderTest(unittest.TestCase):
    """Raw gateway traffic: Semtech UDP packet-forwarder JSON."""

    def rxpk(self, hex_payload, time_text="2026-11-16T08:00:00.000000Z",
             rssi=-41, lsnr=12.5, datr="SF7BW125", freq=923200000):
        payload = bytes.fromhex(hex_payload)
        return {
            "time": time_text,
            "tmst": 1234,
            "chan": 1,
            "rfch": 0,
            "freq": freq,
            "stat": 1,
            "modu": "LORA",
            "datr": datr,
            "codr": "4/5",
            "rssi": rssi,
            "lsnr": lsnr,
            "size": len(payload),
            "data": base64.b64encode(payload).decode(),
        }

    def test_parse_packet_forwarder_list(self):
        first = self.rxpk(COLLAR_HEX)
        second = self.rxpk(STATION_HEX)
        self.assertEqual(parse_packet_forwarder({"rxpk": [first, second]}),
                         [first, second])

    def test_parse_packet_forwarder_single_entry(self):
        entry = self.rxpk(COLLAR_HEX)
        self.assertEqual(parse_packet_forwarder({"rxpk": entry}), [entry])

    def test_parse_rejects_mqtt_message(self):
        with self.assertRaises(CorrelationError):
            parse_packet_forwarder(uplink(COLLAR_EUI, COLLAR_HEX, 1000))

    def test_collar_is_identified_by_frame_shape(self):
        frame = normalise_packet_forwarder(self.rxpk(COLLAR_HEX), COLLAR_EUI)
        self.assertEqual(frame["devEUI"], COLLAR_EUI)
        self.assertEqual(frame["payload_len"], 14)
        self.assertEqual(frame["decoded"]["layout"], "collar")
        self.assertEqual(frame["decoded"]["fields"]["battery_mv"], 3302)
        self.assertEqual(frame["timestamp"], 1794816000)  # 2026-11-16T08:00Z

    def test_motion_frame_is_also_collar(self):
        motion = "a50200" + "00000000" + "1234" + "00" * 24  # 2-row batch
        frame = normalise_packet_forwarder(self.rxpk(motion), COLLAR_EUI)
        self.assertEqual(frame["devEUI"], COLLAR_EUI)
        self.assertEqual(frame["decoded"]["layout"], "collar")

    def test_unrecognised_payload_is_a_station(self):
        frame = normalise_packet_forwarder(self.rxpk("0102030405"), COLLAR_EUI)
        self.assertEqual(frame["devEUI"], STATION_LABEL)
        self.assertEqual(frame["decoded"], {"layout": "raw", "raw": "0102030405"})

    def test_rx_metadata_is_mapped(self):
        frame = normalise_packet_forwarder(self.rxpk(COLLAR_HEX), COLLAR_EUI)
        self.assertEqual(frame["rx"], {"snr": 12.5, "rssi": -41,
                                       "dr": "SF7BW125",
                                       "frequency": 923200000})

    def test_naive_time_is_treated_as_utc(self):
        frame = normalise_packet_forwarder(
            self.rxpk(COLLAR_HEX, time_text="2026-11-16 08:00:00"), COLLAR_EUI)
        self.assertEqual(frame["timestamp"], 1794816000)

    def test_missing_time_is_rejected(self):
        entry = self.rxpk(COLLAR_HEX)
        del entry["time"]
        with self.assertRaises(CorrelationError):
            normalise_packet_forwarder(entry, COLLAR_EUI)

    def test_bad_base64_is_rejected(self):
        entry = self.rxpk(COLLAR_HEX)
        entry["data"] = "not base64!!"
        with self.assertRaises(CorrelationError):
            normalise_packet_forwarder(entry, COLLAR_EUI)

    def test_udp_frames_correlate(self):
        correlator = Correlator(COLLAR_EUI, window_s=120)
        collar = normalise_packet_forwarder(self.rxpk(COLLAR_HEX), COLLAR_EUI)
        station = normalise_packet_forwarder(
            self.rxpk("0102030405", time_text="2026-11-16T08:00:30.000000Z"),
            COLLAR_EUI)

        self.assertEqual(correlator.ingest(collar), [])
        records = correlator.ingest(station)
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["delta_s"], 30)
        self.assertEqual(records[0]["station"]["devEUI"], STATION_LABEL)


if __name__ == "__main__":
    unittest.main(verbosity=2)
