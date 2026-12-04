#!/usr/bin/env bash
set -euo pipefail

DEMO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VENV="$DEMO/.venv"
PY="$VENV/bin/python"

if [[ ! -x "$PY" ]]; then
    echo "Creating host virtual environment in $VENV"
    python3 -m venv "$VENV"
    "$PY" -m pip install --quiet --upgrade pip
    "$PY" -m pip install --quiet -r "$DEMO/tools/host-requirements.txt"
fi

exec "$PY" "$DEMO/tools/activity.py" "$@"
