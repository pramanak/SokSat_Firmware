#!/usr/bin/env bash
set -uo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FAILED=0
COMPOSE=(docker compose --env-file "$DIR/.env.demo" -f "$DIR/docker-compose.yml")

pass() { echo "ok:   $*"; }
warn() { echo "warn: $*"; }
fail() { echo "FAIL: $*"; FAILED=1; }

echo "Human Demo doctor"
echo "================="

if command -v docker >/dev/null 2>&1; then
    pass "docker $(docker --version)"
else
    fail "docker is not installed"
fi

if docker info >/dev/null 2>&1; then
    pass "docker engine is running"
else
    fail "docker engine is not running"
fi

if docker compose version >/dev/null 2>&1; then
    pass "docker compose available"
else
    fail "docker compose plugin is missing"
fi

if command -v python3 >/dev/null 2>&1; then
    pass "$(python3 --version)"
else
    fail "python3 is missing"
fi

if command -v python3 >/dev/null 2>&1; then
    for port in "${HUMAN_DEMO_TCP_PORT:-9000}" "${HUMAN_DEMO_API_PORT:-8000}" "${HUMAN_DEMO_INFLUX_PORT:-18086}"; do
        if command -v ss >/dev/null 2>&1 && ss -ltn "sport = :$port" 2>/dev/null | grep -q LISTEN; then
            warn "port $port is already in use"
        else
            pass "port $port is free"
        fi
    done
fi

if command -v bluetoothctl >/dev/null 2>&1; then
    if bluetoothctl show >/dev/null 2>&1; then
        pass "bluetooth adapter present"
    else
        warn "no powered bluetooth adapter"
    fi
    if id -nG "$USER" | tr ' ' '\n' | grep -qx bluetooth; then
        pass "$USER is in the bluetooth group"
    else
        warn "add $USER to the bluetooth group"
    fi
else
    warn "bluetoothctl missing; use serial fallback"
fi

if docker info >/dev/null 2>&1; then
    if "${COMPOSE[@]}" ps --status running 2>/dev/null | grep -q human-demo; then
        pass "human-demo services are running"
    else
        warn "human-demo services are not running"
    fi
    if curl -fsS --max-time 2 http://127.0.0.1:8000/api/status >/dev/null 2>&1; then
        pass "API /api/status is reachable"
    else
        warn "API /api/status is not reachable on 127.0.0.1:8000"
    fi
fi

if [ "$FAILED" -ne 0 ]; then
    echo
    echo "Doctor found blocking issues."
    exit 1
fi

echo
echo "No blocking issues."
