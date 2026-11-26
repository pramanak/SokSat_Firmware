#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FAILED=0

check() {
    if "$@" >/dev/null 2>&1; then
        echo "ok: $*"
    else
        echo "missing: $*"
        FAILED=1
    fi
}

echo "Human Demo host checks"
echo "======================"

if command -v docker >/dev/null 2>&1; then
    echo "ok: docker $(docker --version)"
    if docker info >/dev/null 2>&1; then
        echo "ok: docker engine running"
    else
        echo "missing: docker engine is not running"
        echo "  start it with: sudo systemctl start docker   (or open Docker Desktop)"
        FAILED=1
    fi
    if docker compose version >/dev/null 2>&1; then
        echo "ok: $(docker compose version --short 2>/dev/null || echo 'compose available')"
    else
        echo "missing: docker compose plugin"
        FAILED=1
    fi
else
    echo "missing: docker"
    echo "  install: https://docs.docker.com/engine/install/"
    echo "  or:      curl -fsSL https://get.docker.com | sh"
    FAILED=1
fi

if command -v python3 >/dev/null 2>&1; then
    echo "ok: $(python3 --version)"
else
    echo "missing: python3"
    FAILED=1
fi

if command -v bluetoothctl >/dev/null 2>&1; then
    if bluetoothctl show >/dev/null 2>&1; then
        echo "ok: bluetooth adapter available"
    else
        echo "warn: bluetoothctl found but no adapter is powered"
    fi
    if id -nG "$USER" | tr ' ' '\n' | grep -qx bluetooth; then
        echo "ok: $USER is in the bluetooth group"
    else
        echo "warn: add $USER to the bluetooth group: sudo usermod -aG bluetooth $USER"
    fi
else
    echo "warn: bluetoothctl not found (serial transport still works)"
fi

if [ ! -x "$DIR/.venv/bin/python" ]; then
    echo "creating host virtual environment in $DIR/.venv"
    python3 -m venv "$DIR/.venv"
fi
"$DIR/.venv/bin/python" -m pip install --quiet --upgrade pip
"$DIR/.venv/bin/python" -m pip install --quiet -r "$DIR/tools/host-requirements.txt"
echo "ok: host bridge dependencies installed"

if [ "$FAILED" -eq 0 ]; then
    if docker compose --env-file "$DIR/.env.demo" -f "$DIR/docker-compose.yml" config >/dev/null 2>&1; then
        echo "ok: docker-compose configuration is valid"
    else
        echo "missing: docker-compose configuration is invalid"
        FAILED=1
    fi
fi

if [ "$FAILED" -ne 0 ]; then
    echo
    echo "Resolve the items above, then re-run $0"
    exit 1
fi

echo
echo "Ready. Start the stack with:"
echo "  docker compose --env-file $DIR/.env.demo -f $DIR/docker-compose.yml up -d --build"
echo "Then run the bridge:"
echo "  $DIR/scripts/bridge.sh"
