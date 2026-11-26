#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PY="$DIR/.venv/bin/python"

if [ ! -x "$PY" ]; then
    echo "Creating host virtual environment in $DIR/.venv"
    python3 -m venv "$DIR/.venv"
    "$PY" -m pip install --quiet --upgrade pip
    "$PY" -m pip install --quiet -r "$DIR/tools/host-requirements.txt"
fi

exec "$PY" "$DIR/tools/bridge.py" "$@"
