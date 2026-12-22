#!/usr/bin/env bash
# Run the CEF POC on the local X display with remote debugging enabled.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN_DIR="$ROOT/build/host/poc/Release"

if [[ ! -x "$BIN_DIR/cef_poc" ]]; then
  echo "cef_poc not built. Run: cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DUSE_SANDBOX=OFF && ninja -C build -j8" >&2
  exit 1
fi

DISPLAY="${DISPLAY:-:99}" "$BIN_DIR/cef_poc" --url="${1:-https://example.com}" &
echo "started cef_poc (pid $!) on DISPLAY=${DISPLAY:-:99}; CDP at http://127.0.0.1:9222"
