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
echo "1) ingest status"
curl -fsS --max-time 3 http://127.0.0.1:9101/status | python3 -m json.tool

echo
echo "2) InfluxDB point counts"
"${COMPOSE[@]}" exec -T influxdb influx query \
    'from(bucket:"human-demo") |> range(start:-10m) |> count()' \
    --org "${INFLUX_ORG:-human-demo}" \
    --token "${INFLUX_TOKEN:-human-demo-token}" \
    --host http://localhost:8086

echo
echo "3) session files"
"${COMPOSE[@]}" exec -T ingest ls -l /data/sessions

echo
echo "4) isolation"
docker network ls --filter name=human-demo-net
docker volume ls --filter name=human-demo-

echo
echo "Verification finished."
