#!/bin/bash
# Run a command in the native-gcc image with the repo mounted at /repo.
#   ./scripts/native.sh "gcc -O2 -ffast-math -o /tmp/t scripts/test_state.c src/dsp/zikzik.c -lm && /tmp/t"
set -e
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
WIN_ROOT="$(cd "$ROOT" && pwd -W 2>/dev/null || echo "$ROOT")"
docker image inspect zikzik-native >/dev/null 2>&1 || \
    docker build -q -t zikzik-native -f "$SCRIPT_DIR/Dockerfile.native" "$SCRIPT_DIR" >/dev/null
MSYS_NO_PATHCONV=1 docker run --rm -v "$WIN_ROOT:/repo" -w /repo zikzik-native bash -c "$1"
