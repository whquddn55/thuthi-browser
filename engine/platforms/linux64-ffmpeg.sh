# shellcheck shell=bash disable=SC2034 # the variables are read by engine/build.sh
# Linux x64 with FFmpeg as a file of its own, libffmpeg.so, without the decoders
# of H.264 and AAC. This one may be published: the computer of the user can put
# one with the decoders in its place, such as Canonical's (snap chromium-ffmpeg).
# Sourced by engine/build.sh: see load_platform there.

# shellcheck source-path=SCRIPTDIR source=linux64.sh
source "$(dirname "${BASH_SOURCE[0]}")/linux64.sh"
OWN_DECODERS=false
LINUX_GN_DEFINES="is_component_ffmpeg=true"

platform_distrib() {
  cp "$OUT/libffmpeg.so" "$1/Release/" || fail "The build has no libffmpeg.so."
  # What the engine takes from it, to compare another file with.
  nm -D --undefined-only "$OUT/libcef.so" | grep -oE '\b(av|sws|swr)[a-z0-9_]*' | sort -u > "$1/ffmpeg-symbols.txt"
}
