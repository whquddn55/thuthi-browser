#!/usr/bin/env bash
# Download the CEF minimal binary distribution for a platform into third_party/cef.
# Usage: scripts/fetch-cef.sh linux64|macosx64|macosarm64|windows64|windows32|...
# Optional: scripts/fetch-cef.sh <platform> <cef_version_prefix>
# The default is our own build of the version the host is written against, which
# plays H.264 and AAC (engine/), where engine/engines.txt has one. A version, or
# "latest" for the newest stable one, takes the official build instead.
set -euo pipefail

PLATFORM="${1:-}"
if [[ -z "$PLATFORM" ]]; then
  echo "usage: $0 <linux64|macosx64|macosarm64|windows64|windows32>" >&2
  exit 1
fi
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$ROOT/third_party/cef"

if [[ -z "${2:-}" ]] && read -r _ SHA256 URL < <(grep "^$PLATFORM " "$ROOT/engine/engines.txt" | tr -d '\r'); then
  echo "Downloading $URL"
  FILE="$ROOT/third_party/cef/engine.tar.bz2"
  curl -fL --retry 3 -o "$FILE" "$URL"
  echo "$SHA256  $FILE" | sha256sum -c -
  NAME="$(tar -tf "$FILE" | sed -n '1s|/.*||p')"
  rm -rf "${ROOT:?}/third_party/cef/${NAME:?}"
  tar -xf "$FILE" -C "$ROOT/third_party/cef"
  rm -f "$FILE"
  echo "Extracted: $ROOT/third_party/cef/$NAME"
  exit
fi

PREFIX="${2:-158.0.7}"
[[ "$PREFIX" == latest ]] && PREFIX=""
INDEX="$ROOT/third_party/cef/index.json"
curl -fsSL "https://cef-builds.spotifycdn.com/index.json" -o "$INDEX"

# Python on Windows ends lines with CR LF, and a CR inside the URL breaks curl.
RESULT="$(python3 - "$INDEX" "$PLATFORM" "$PREFIX" <<'PY' | tr -d '\r'
import json, sys
from urllib.parse import quote
index, platform, prefix = sys.argv[1], sys.argv[2], sys.argv[3]
data = json.load(open(index, encoding='utf-8'))
versions = data.get(platform, {}).get('versions', [])

def ver(v):
    return tuple(int(x) for x in v['chromium_version'].split('+')[0].split('-')[0].split('.')[:3])

def stable(v):
    # CEF channel is encoded in the file names (beta). Prefer versions whose files
    # are not beta/alpha and are minimal.
    return not any(f['type'] == 'minimal' and 'beta' in f['name'] for f in v['files'])

cands = [v for v in versions if stable(v) and any(f['type'] == 'minimal' for f in v['files'])]
if prefix:
    cands = [v for v in cands if v['cef_version'].startswith(prefix)]
if not cands:
    raise SystemExit(f'no minimal CEF build found for {platform}')
v = max(cands, key=ver)
f = next(f for f in v['files'] if f['type'] == 'minimal')
url = 'https://cef-builds.spotifycdn.com/' + quote(f['name'])
print(f['name'], f['sha1'], url)
PY
)"
read -r NAME SHA1 URL <<<"$RESULT"
echo "Downloading $NAME"
curl -fL --retry 3 -o "$ROOT/third_party/cef/$NAME" "$URL"
echo "$SHA1  $ROOT/third_party/cef/$NAME" | sha1sum -c -
tar -xf "$ROOT/third_party/cef/$NAME" -C "$ROOT/third_party/cef"
rm -f "$ROOT/third_party/cef/$NAME"
echo "Extracted: $ROOT/third_party/cef/${NAME%.tar.*}"
