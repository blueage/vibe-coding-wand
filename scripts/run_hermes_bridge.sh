#!/bin/sh
# Run the TR205 Hermes voice bridge under Hermes's Python runtime
DIR=$(cd "$(dirname "$0")" && pwd)
# Optional local config (API keys etc.), kept out of the repo.
ENV_FILE="${HERMES_BRIDGE_ENV:-/home/bluez/.config/tr205-hermes.env}"
if [ -f "$ENV_FILE" ]; then
    set -a
    . "$ENV_FILE"
    set +a
fi
PY=$(ls -d /home/bluez/.hermes/tools/python-*/bin/python3 2>/dev/null | sort -V | tail -n 1)
[ -n "$PY" ] || PY=/usr/bin/python3
SHERPA_DIR="${HERMES_BRIDGE_SHERPA_DIR:-/home/bluez/.local/share/tr205-hermes/sherpa}"
PYLIB_DIR="${HERMES_BRIDGE_PYLIB_DIR:-/home/bluez/.local/share/tr205-hermes/pylib}"
for d in "$SHERPA_DIR" "$PYLIB_DIR"; do
    if [ -d "$d" ]; then
        PYTHONPATH="$d${PYTHONPATH:+:$PYTHONPATH}"
    fi
done
exec env HERMES_HOME=/home/bluez/.hermes PYTHONPATH="$PYTHONPATH" "$PY" "$DIR/hermes_bridge.py"
