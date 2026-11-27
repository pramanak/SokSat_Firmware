#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
COMPOSE=(docker compose --env-file "$DIR/.env.demo" -f "$DIR/docker-compose.yml")

set -a
# shellcheck disable=SC1091
. "$DIR/.env.demo"
set +a

echo "Human Demo verification"
echo "======================="

echo
echo "1) API status"
curl -fsS --max-time 3 http://127.0.0.1:8000/api/status | python3 -m json.tool

echo
echo "2) API live snapshot"
curl -fsS --max-time 3 http://127.0.0.1:8000/api/live | python3 -m json.tool

echo
echo "3) recordings"
curl -fsS --max-time 3 http://127.0.0.1:8000/api/sessions | python3 -m json.tool

echo
echo "4) InfluxDB point counts"
"${COMPOSE[@]}" exec -T influxdb influx query \
    'from(bucket:"human-demo") |> range(start:-10m) |> count()' \
    --org "${INFLUX_ORG:-human-demo}" \
    --token "${INFLUX_TOKEN:-human-demo-token}" \
    --host http://localhost:8086

echo
echo "5) session files"
"${COMPOSE[@]}" exec -T api ls -l /data/sessions

echo
echo "6) isolation"
docker network ls --filter name=human-demo-net
docker volume ls --filter name=human-demo-

echo
echo "7) dashboard"
curl -fsS --max-time 3 http://127.0.0.1:8000/ >/dev/null && echo "dashboard ok"

echo
echo "Verification finished."
