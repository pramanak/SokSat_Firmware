#!/usr/bin/env python3
"""
gateway_matching.py - server-side correlation of collar and weight-station
uplinks (FW-08).

The RAK7266S gateway forwards both nodes to the network server, which
republishes every uplink on

    application/<app>/device/<DevEUI>/rx

Identity therefore comes from the LoRaWAN DevEUI: the collar is the one
configured here with --collar, every other device in the application is a
weight station.  Nothing has to be added to the collar payload.

The collar sends typed fPort 2 frames (temperature, IMU, activity,
status) of at most 16 bytes each.  The weight station is a separate node
with teammate-owned firmware, so its payload layout is not assumed here:
the module tries the collar decoder first and falls back to keeping the
raw bytes.  A different layout can be plugged in with --station-decoder
module:function (the callable takes bytes and returns a JSON-serialisable
dict).

Correlation rule: a station frame and the most recent collar frame are
paired when they are at most --window seconds apart.  Each station frame is
used once, so a collar frame cannot claim the same weighing twice.  The
order of arrival does not matter (a station frame that arrives first is
kept until a collar frame inside the window shows up).

Usage:
    # live, against the network server on the gateway
    python3 tools/gateway_matching.py --mqtt 192.168.0.99 \
        --collar 0080e115069a42b6

    # replay NS JSON lines captured with mosquitto_sub
    mosquitto_sub -t 'application/soksat/device/+/rx' -v > uplinks.txt
    python3 tools/gateway_matching.py --stdin --collar 0080e115069a42b6 \
        < uplinks.txt

    # raw gateway traffic: Semtech UDP packet-forwarder JSON on port 1700
    python3 tools/gateway_matching.py --udp 1700 \
        --collar 0080e115069a42b6

    # publish the correlated records back on the broker
    python3 tools/gateway_matching.py --mqtt 192.168.0.99 \
        --collar 0080e115069a42b6 --out-topic application/soksat/correlated
"""

import argparse
import base64
import binascii
import json
import sys
from datetime import datetime, timezone
from typing import Callable, Dict, List, Optional

try:
    from tools.decode_payload import DecodeError, is_collar_frame
    from tools.decode_payload import decode as decode_collar
except ImportError:  # running from inside tools/
    from decode_payload import DecodeError, is_collar_frame
    from decode_payload import decode as decode_collar

SCHEMA_VERSION = 1
COLLAR_PORT = 2
DEFAULT_WINDOW_S = 120

# Raw packet-forwarder traffic has no DevEUI (the network server resolves it),
# so station frames are grouped under this synthetic identity.
STATION_LABEL = "station"


class CorrelationError(ValueError):
    """Raised when an uplink record cannot be normalised."""


def parse_topic(topic: str):
    """Return (application, dev_eui) for an uplink topic, else None."""
    parts = topic.split("/")
    if len(parts) != 5 or parts[0] != "application" or parts[2] != "device":
        return None
    if parts[4] != "rx":
        return None
    return parts[1], parts[3]


def decode_station(payload: bytes) -> dict:
    """
    Decode a weight-station payload.

    The station firmware is owned by another team and its layout is not
    frozen here, so the collar layout is tried first and the raw bytes are
    kept when it does not apply.  A real station decoder can be plugged in
    with --station-decoder.
    """
    try:
        return {"layout": "collar", "fields": decode_collar(payload)}
    except DecodeError:
        return {"layout": "raw", "raw": payload.hex()}


def _decode_payload_hex(text: str) -> bytes:
    try:
        return bytes.fromhex(text)
    except (binascii.Error, ValueError) as exc:
        raise CorrelationError(f"bad payload hex: {exc}") from exc


def normalise_uplink(message: dict, collar_dev_eui: str,
                     station_decoder: Callable[[bytes], dict] = decode_station) -> dict:
    """
    Turn one NS uplink message into the flat record used by the correlator.

    The payload layout is chosen by DevEUI, not by fPort: both nodes use
    fPort 2 for telemetry, so only the DevEUI says which decoder applies.

    Raises CorrelationError when the mandatory fields are missing; the
    caller can then skip the frame instead of aborting the subscription.
    """
    try:
        dev_eui = str(message["devEUI"]).lower()
        timestamp = int(message["timestamp"])
        f_port = int(message.get("fPort", 0))
        f_cnt = int(message.get("fCnt", 0))
        raw = message.get("data", "")
    except (KeyError, TypeError, ValueError) as exc:
        raise CorrelationError(f"missing uplink field: {exc}") from exc

    if "data_encode" in message and message["data_encode"] != "base64":
        raise CorrelationError(f"unsupported encoding {message['data_encode']!r}")

    try:
        payload = base64.b64decode(raw, validate=True)
    except (binascii.Error, ValueError) as exc:
        raise CorrelationError(f"bad base64 payload: {exc}") from exc

    if dev_eui == collar_dev_eui.strip().lower():
        try:
            decoded = {"layout": "collar", "fields": decode_collar(payload)}
        except DecodeError:
            decoded = {"layout": "raw", "raw": payload.hex()}
    else:
        decoded = station_decoder(payload)

    rx_info = (message.get("rxInfo") or [{}])[0] or {}
    tx_info = message.get("txInfo") or {}

    return {
        "devEUI": dev_eui,
        "fCnt": f_cnt,
        "fPort": f_port,
        "timestamp": timestamp,
        "payload": payload.hex(),
        "payload_len": len(payload),
        "decoded": decoded,
        "rx": {
            "snr": rx_info.get("loRaSNR"),
            "rssi": rx_info.get("rssi"),
            "dr": tx_info.get("dr"),
            "frequency": tx_info.get("frequency"),
        },
    }


def parse_packet_forwarder(message) -> List[dict]:
    """
    Return the ``rxpk`` entries of a Semtech UDP packet-forwarder message.

    The gateway emits ``{"rxpk": [ ... ]}`` datagrams; captures often keep
    one datagram per line, and a single entry is accepted unwrapped as well.
    """
    if isinstance(message, dict) and "rxpk" in message:
        entries = message["rxpk"]
        if isinstance(entries, dict):
            return [entries]
        if isinstance(entries, list):
            return [entry for entry in entries if isinstance(entry, dict)]
        raise CorrelationError("rxpk must be a list or an object")
    raise CorrelationError("not a packet-forwarder message")


def _packet_forwarder_time(rxpk: dict) -> int:
    """Convert the gateway's ISO-8601 ``time`` field to Unix seconds."""
    text = rxpk.get("time")
    if not text:
        raise CorrelationError("packet-forwarder frame has no time field")
    try:
        stamp = datetime.fromisoformat(str(text).replace("Z", "+00:00"))
    except ValueError as exc:
        raise CorrelationError(f"bad packet-forwarder time {text!r}") from exc
    if stamp.tzinfo is None:
        # A gateway without GPS/NTP omits the offset; treat it as UTC.
        stamp = stamp.replace(tzinfo=timezone.utc)
    return int(stamp.timestamp())


def normalise_packet_forwarder(rxpk: dict, collar_dev_eui: str,
                               station_decoder: Callable[[bytes], dict] = decode_station) -> dict:
    """
    Turn one packet-forwarder ``rxpk`` entry into the flat correlator record.

    A raw UDP packet carries no DevEUI, so identity is inferred from the
    payload: the collar's typed frames (temperature, IMU, activity, status)
    are recognisable by marker, type and length, everything else is treated
    as a station. When both nodes send collar-shaped frames, use the MQTT
    source instead: the network server adds the DevEUI there.
    """
    try:
        raw = rxpk["data"]
    except (KeyError, TypeError) as exc:
        raise CorrelationError(f"missing rxpk field: {exc}") from exc

    timestamp = _packet_forwarder_time(rxpk)

    try:
        payload = base64.b64decode(raw, validate=True)
    except (binascii.Error, ValueError) as exc:
        raise CorrelationError(f"bad base64 payload: {exc}") from exc

    if is_collar_frame(payload):
        dev_eui = collar_dev_eui.strip().lower()
        decoded = {"layout": "collar", "fields": decode_collar(payload)}
    else:
        dev_eui = STATION_LABEL
        decoded = station_decoder(payload)

    return {
        "devEUI": dev_eui,
        "fCnt": 0,
        "fPort": 0,
        "timestamp": timestamp,
        "payload": payload.hex(),
        "payload_len": len(payload),
        "decoded": decoded,
        "rx": {
            "snr": rxpk.get("lsnr"),
            "rssi": rxpk.get("rssi"),
            "dr": rxpk.get("datr"),
            "frequency": rxpk.get("freq"),
        },
    }


def _summary(frame: dict) -> dict:
    """Stable subset of a frame that goes into a correlation record."""
    return {
        "devEUI": frame["devEUI"],
        "fCnt": frame["fCnt"],
        "timestamp": frame["timestamp"],
        "decoded": frame["decoded"],
        "rx": frame["rx"],
    }


class Correlator:
    """Pair station weighings with the collar telemetry around them."""

    def __init__(self, collar_dev_eui: str, window_s: int = DEFAULT_WINDOW_S,
                 emit_unpaired: bool = False):
        if window_s <= 0:
            raise ValueError("window_s must be positive")
        self.collar_dev_eui = collar_dev_eui.strip().lower()
        self.window_s = window_s
        self.emit_unpaired = emit_unpaired
        self._collar: Optional[dict] = None
        # devEUI -> station frames not correlated yet, oldest first
        self._pending: Dict[str, List[dict]] = {}

    def is_collar(self, dev_eui: str) -> bool:
        return dev_eui.strip().lower() == self.collar_dev_eui

    def ingest(self, frame: dict) -> List[dict]:
        """Feed one normalised frame, return the records it completes."""
        if self.is_collar(frame["devEUI"]):
            self._collar = frame
            return self._match_pending(frame)

        pending = self._pending.setdefault(frame["devEUI"], [])
        pending.append(frame)
        self._prune(pending, frame["timestamp"])

        if self._collar is not None:
            delta = abs(frame["timestamp"] - self._collar["timestamp"])
            if delta <= self.window_s:
                pending.pop()
                return [self._record(self._collar, frame, delta)]

        if self.emit_unpaired:
            pending.pop()
            return [self._unpaired_record(frame)]
        return []

    def _match_pending(self, collar: dict) -> List[dict]:
        records: List[dict] = []
        for dev_eui, pending in self._pending.items():
            self._prune(pending, collar["timestamp"])
            while pending:
                delta = abs(collar["timestamp"] - pending[0]["timestamp"])
                if delta > self.window_s:
                    break
                records.append(self._record(collar, pending.pop(0), delta))
        return records

    def _prune(self, pending: List[dict], now_s: int) -> None:
        """Drop frames that can no longer be paired with anything."""
        while pending and abs(now_s - pending[0]["timestamp"]) > self.window_s:
            pending.pop(0)

    def _record(self, collar: dict, station: dict, delta_s: int) -> dict:
        return {
            "schema": SCHEMA_VERSION,
            "type": "soksat.correlation",
            "paired": True,
            "timestamp": max(collar["timestamp"], station["timestamp"]),
            "delta_s": delta_s,
            "window_s": self.window_s,
            "collar": _summary(collar),
            "station": _summary(station),
        }

    def _unpaired_record(self, station: dict) -> dict:
        return {
            "schema": SCHEMA_VERSION,
            "type": "soksat.correlation",
            "paired": False,
            "timestamp": station["timestamp"],
            "delta_s": None,
            "window_s": self.window_s,
            "collar": None,
            "station": _summary(station),
        }


def _load_station_decoder(spec: str) -> Callable[[bytes], dict]:
    module_name, _, func_name = spec.partition(":")
    if not module_name or not func_name:
        raise SystemExit(f"--station-decoder expects module:function, got {spec!r}")
    module = __import__(module_name, fromlist=[func_name])
    func = getattr(module, func_name)
    if not callable(func):
        raise SystemExit(f"{spec} is not callable")
    return func


def _iter_stdin():
    """Yield (topic, message) from `mosquitto_sub -v` or bare JSON lines."""
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        topic = None
        if line.startswith("application/"):
            topic, _, payload = line.partition(" ")
            if not payload:
                continue
            line = payload
        try:
            yield topic, json.loads(line)
        except json.JSONDecodeError:
            continue


def _publish_records(records: List[dict],
                     publisher: Optional[Callable[[str], None]] = None) -> None:
    for record in records:
        text = json.dumps(record, sort_keys=True)
        print(text, flush=True)
        if publisher is not None:
            publisher(text)


def _emit_message(correlator: Correlator, message,
                  station_decoder: Callable[[bytes], dict],
                  publisher: Optional[Callable[[str], None]] = None) -> None:
    """Route one decoded JSON message to the right normaliser."""
    try:
        entries = parse_packet_forwarder(message)
    except CorrelationError:
        _emit(correlator, message, station_decoder, publisher)
        return

    for rxpk in entries:
        try:
            frame = normalise_packet_forwarder(rxpk, correlator.collar_dev_eui,
                                               station_decoder)
        except CorrelationError as exc:
            print(f"skip rxpk: {exc}", file=sys.stderr)
            continue
        _publish_records(correlator.ingest(frame), publisher)


def _run_stdin(correlator: Correlator, out_topic: Optional[str],
               station_decoder: Callable[[bytes], dict]) -> int:
    publisher = None
    if out_topic:
        publisher = _make_publisher("127.0.0.1", 1883, out_topic)
    for _, message in _iter_stdin():
        _emit_message(correlator, message, station_decoder, publisher)
    return 0


def _run_udp(args, correlator: Correlator,
             station_decoder: Callable[[bytes], dict]) -> int:
    """Listen for Semtech UDP packet-forwarder JSON datagrams."""
    import socket

    publisher = None
    if args.out_topic:
        publisher = _make_publisher("127.0.0.1", 1883, args.out_topic)

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((args.udp_bind, args.udp))
    print(f"listening for packet-forwarder JSON on {args.udp_bind}:{args.udp}",
          file=sys.stderr)

    try:
        while True:
            data, _addr = sock.recvfrom(65535)
            try:
                message = json.loads(data.decode("utf-8", "replace"))
            except json.JSONDecodeError:
                continue
            _emit_message(correlator, message, station_decoder, publisher)
    except KeyboardInterrupt:
        return 0


def _make_publisher(host: str, port: int, topic: str):
    try:
        import paho.mqtt.client as mqtt
    except ImportError as exc:  # pragma: no cover - depends on the host
        raise SystemExit("--out-topic needs paho-mqtt: pip install paho-mqtt") from exc
    client = _new_client(mqtt)
    client.connect(host, port)
    client.loop_start()
    return lambda payload: client.publish(topic, payload)


def _new_client(mqtt):
    """Create a client on paho 2.x, falling back to the 1.x constructor."""
    version = getattr(mqtt, "CallbackAPIVersion", None)
    if version is not None:
        return mqtt.Client(version.VERSION2)
    return mqtt.Client()  # pragma: no cover - paho 1.x only


def _connect_succeeded(reason_code) -> bool:
    is_failure = getattr(reason_code, "is_failure", None)
    if is_failure is not None:
        return not is_failure
    return reason_code == 0  # pragma: no cover - paho 1.x only


def _emit(correlator: Correlator, message: dict,
          station_decoder: Callable[[bytes], dict],
          publisher: Optional[Callable[[str], None]] = None) -> None:
    try:
        frame = normalise_uplink(message, correlator.collar_dev_eui, station_decoder)
    except CorrelationError as exc:
        print(f"skip uplink: {exc}", file=sys.stderr)
        return

    _publish_records(correlator.ingest(frame), publisher)


def _run_mqtt(args, correlator: Correlator,
              station_decoder: Callable[[bytes], dict]) -> int:
    try:
        import paho.mqtt.client as mqtt
    except ImportError as exc:  # pragma: no cover - depends on the host
        raise SystemExit("MQTT mode needs paho-mqtt: pip install paho-mqtt") from exc

    published_topic = None
    if args.out_topic:
        published_topic = (args.mqtt, args.mqtt_port, args.out_topic)
    publisher = _make_publisher(*published_topic) if published_topic else None

    def on_connect(client, _userdata, _flags, reason_code, _properties=None):
        if not _connect_succeeded(reason_code):
            print(f"MQTT connect failed: rc={reason_code}", file=sys.stderr)
            return
        client.subscribe(args.topic, qos=args.qos)
        print(f"subscribed to {args.topic} on {args.mqtt}", file=sys.stderr)

    def on_message(_client, _userdata, message):
        try:
            payload = json.loads(message.payload.decode("utf-8", "replace"))
        except json.JSONDecodeError:
            return
        topic = message.topic.decode("utf-8", "replace") if isinstance(message.topic, bytes) else message.topic
        if parse_topic(topic) is None:
            return
        _emit(correlator, payload, station_decoder, publisher)

    client = _new_client(mqtt)
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(args.mqtt, args.mqtt_port, keepalive=30)
    client.loop_forever()
    return 0


def main(argv: Optional[list] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Correlate collar telemetry with weight-station uplinks")
    parser.add_argument("--collar", required=True,
                        help="DevEUI of the collar (all other devices are stations)")
    parser.add_argument("--window", type=int, default=DEFAULT_WINDOW_S,
                        help=f"pairing window in seconds (default {DEFAULT_WINDOW_S})")
    parser.add_argument("--emit-unpaired", action="store_true",
                        help="also print station frames that found no collar frame")
    parser.add_argument("--station-decoder", default=None,
                        help="module:function used to decode station payloads")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--mqtt", help="broker host to subscribe to")
    source.add_argument("--stdin", action="store_true",
                        help="read `mosquitto_sub -v`, JSON lines or packet-forwarder JSON")
    source.add_argument("--udp", type=int, metavar="PORT",
                        help="listen for Semtech UDP packet-forwarder JSON on PORT")
    parser.add_argument("--udp-bind", default="0.0.0.0",
                        help="UDP bind address (default 0.0.0.0)")
    parser.add_argument("--mqtt-port", type=int, default=1883)
    parser.add_argument("--topic", default="application/+/device/+/rx",
                        help="uplink topic filter (default application/+/device/+/rx)")
    parser.add_argument("--qos", type=int, default=0)
    parser.add_argument("--out-topic", default=None,
                        help="publish correlated records to this topic")

    args = parser.parse_args(argv)

    station_decoder = (decode_station if args.station_decoder is None
                       else _load_station_decoder(args.station_decoder))
    correlator = Correlator(args.collar, args.window, args.emit_unpaired)

    if args.stdin:
        return _run_stdin(correlator, args.out_topic, station_decoder)
    if args.udp is not None:
        return _run_udp(args, correlator, station_decoder)
    return _run_mqtt(args, correlator, station_decoder)


if __name__ == "__main__":
    sys.exit(main())
