#!/usr/bin/env bash
#
# Build and run every host-side test in the repository.
#
# Usage:
#   tests/run_tests.sh
#
set -euo pipefail

cd "$(dirname "$0")/.."

CC="${CC:-gcc}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/soksat_tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

CFLAGS=(-std=c99 -Wall -Wextra -Werror)
INC=(-I Soksat_v1.1/Core/Inc)

echo "== building =="

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/downlink.c tests/test_downlink.c \
  -o "$OUT/test_downlink"

"$CC" "${CFLAGS[@]}" -DTIME_SYNC_HOST_TEST \
  "${INC[@]}" -I Soksat_v1.1/Utilities/misc \
  Soksat_v1.1/Core/Src/time_sync.c tests/test_time_sync.c \
  -o "$OUT/test_time_sync"

"$CC" "${CFLAGS[@]}" -DPOWER_STATE_HOST_TEST "${INC[@]}" \
  Soksat_v1.1/Core/Src/power_state.c tests/test_power_state.c \
  -o "$OUT/test_power_state"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/data_packet.c tests/test_data_packet.c \
  -o "$OUT/test_data_packet"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/tx_plan.c tests/test_tx_plan.c \
  -o "$OUT/test_tx_plan"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/motion_buf.c tests/test_motion_buf.c \
  -o "$OUT/test_motion_buf"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/led_pattern.c tests/test_led_pattern.c \
  -o "$OUT/test_led_pattern"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/led_status.c tests/test_led_status.c \
  -o "$OUT/test_led_status"

"$CC" "${CFLAGS[@]}" "${INC[@]}" \
  Soksat_v1.1/Core/Src/led_beacon.c Soksat_v1.1/Core/Src/led_pattern.c \
  tests/test_led_beacon.c -o "$OUT/test_led_beacon"

echo
echo "== running =="

"$OUT/test_downlink"
"$OUT/test_time_sync"
"$OUT/test_power_state"
"$OUT/test_data_packet"
"$OUT/test_tx_plan"
"$OUT/test_motion_buf"
"$OUT/test_led_pattern"
"$OUT/test_led_status"
"$OUT/test_led_beacon"
python3 tests/test_decode_payload.py
python3 tests/test_gateway_matching.py
python3 tests/test_soak_report.py

echo
echo "ALL HOST TESTS PASSED"
