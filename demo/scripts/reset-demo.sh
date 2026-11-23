#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "This removes the human-demo containers AND volumes:"
echo "  human-demo-influx-data"
echo "  human-demo-influx-config"
echo "  human-demo-sessions"
echo
read -r -p "Type 'human-demo' to continue: " answer
if [ "$answer" != "human-demo" ]; then
    echo "Aborted."
    exit 1
fi

docker compose --env-file "$DIR/.env.demo" -f "$DIR/docker-compose.yml" down -v
echo "Human Demo environment removed."
