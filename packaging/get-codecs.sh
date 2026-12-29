#!/bin/sh
# Gets what plays H.264 and AAC, the formats of most video on the web (Linux).
# They are covered by patents, so the browser comes with an FFmpeg that lacks
# them. Canonical gives out one that has them, for browsers that may not do so
# themselves (https://snapcraft.io/chromium-ffmpeg). This takes the one of our
# engine's version out of that file and puts it in the place of ours.
#   get-codecs.sh [folder of the browser]
# A new engine needs new numbers: engine/README.md.
set -eu
cd "${1:-$(dirname "$0")}"

# FFmpeg git-2026-10-02-bb6ce62622, which Chromium 158 has as well.
url=https://api.snapcraft.io/api/v1/snaps/download/XXzVIXswXKHqlUATPqGCj2w2l7BxosS8_124.snap
from=5612332  # The file lies in one piece there, compressed with xz.
size=1158604
original=a507c9556c2b72b7336070a97c38903c3643b758a5bbcc7284eb501bcc690d63
# It asks for glibc 2.38 because of five functions, which the browser itself has
# for older systems (host/views/linux_codecs.cpp). The flag here makes that a wish.
flag=50132
final=aca97c8557a5abb79f2ff011e8e0b613c3ca6c20166d3c38b573b1c214585f43

is() { [ "$(sha256sum < "$1" | cut -d' ' -f1)" = "$2" ]; }
[ -f libffmpeg.so ] || exit 0  # an engine that has it all inside
if is libffmpeg.so "$final"; then exit 0; fi

new="$(mktemp ./libffmpeg.so.XXXXXX)"
trap 'rm -f "$new"' EXIT
curl -fsSL --max-time 180 -r "$from-$((from + size - 1))" "$url" | xz -dc > "$new"
is "$new" "$original"
printf '\002' | dd of="$new" bs=1 seek="$flag" conv=notrunc 2>/dev/null
is "$new" "$final"
chmod 755 "$new"
mv -f "$new" libffmpeg.so
