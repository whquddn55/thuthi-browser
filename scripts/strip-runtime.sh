#!/usr/bin/env bash
# Shrink the runtime libcef.so (1.4GB with debug info -> ~460MB) and save a
# few MB of PSS. Keeps the original in third_party/ intact.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TARGET="$ROOT/build/host/poc/Release/libcef.so"
strip --strip-debug "$TARGET"
ls -lh "$TARGET"
