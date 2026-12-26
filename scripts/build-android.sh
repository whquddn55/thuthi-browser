#!/usr/bin/env bash
# Builds the Android app in Docker; no JDK or Android SDK is needed here.
#   scripts/build-android.sh [release|debug|test]
# The first run makes the image (android/Dockerfile). ANDROID_BUILDER_IMAGE names
# another one with JDK 17, platform android-36 and build-tools 36.0.0.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
image="${ANDROID_BUILDER_IMAGE:-}"
# Prefer the builder image the other apps on this PC share.
if [[ -z "${image}" ]]; then
  image=thuthi-browser-android
  if docker image inspect ntfy-android-builder >/dev/null 2>&1; then image=ntfy-android-builder; fi
fi
variant="${1:-release}"

in_docker() {
  docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -e GRADLE_USER_HOME=/tmp/gradle-cache \
    -v "${root}":/workspace -v "${root}/.docker-gradle-cache":/tmp/gradle-cache \
    -w /workspace/android "${image}" "$@"
}

if ! docker image inspect "${image}" >/dev/null 2>&1; then
  docker build -t "${image}" - <"${root}/android/Dockerfile"
fi
mkdir -p "${root}/.docker-gradle-cache"
case "${variant}" in
  test) in_docker ./gradlew --no-daemon -q :app:testDebugUnitTest; exit ;;
  release | debug) ;;
  *) echo "usage: $0 [release|debug|test]" >&2; exit 2 ;;
esac

# Keep android/signing.*: without them an installed app cannot be updated.
if [[ "${variant}" == release && ! -e "${root}/android/signing.keystore" ]]; then
  (
    umask 077
    password="$(head -c 24 /dev/urandom | base64 | tr -d '/+=')"
    echo "password=${password}" >"${root}/android/signing.properties"
    in_docker keytool -genkeypair -keystore signing.keystore -storetype PKCS12 \
      -storepass "${password}" -alias thuthi-browser -keyalg RSA -keysize 4096 \
      -validity 20000 -dname "CN=thuthi-browser"
    chmod 600 "${root}/android/signing.keystore"
  )
fi

in_docker ./gradlew --no-daemon -q ":app:assemble${variant^}"
mkdir -p "${root}/releases"
for abi in arm64-v8a x86_64; do
  apk="${root}/releases/thuthi-browser-${variant}-${abi}.apk"
  cp "${root}/android/app/build/outputs/apk/${variant}/app-${abi}-${variant}.apk" "${apk}"
  ls -lh "${apk}" | awk '{print $5, $NF}'
done
