#!/usr/bin/env bash
# Signs the Mac app with the certificate of the releases, always the same one:
# macOS remembers what the user allowed for "this name, signed with this
# certificate". See scripts/make-signing-keys.sh.
#   scripts/sign-mac.sh <app> [identity]
# MAC_CERTIFICATE (base64) and MAC_CERTIFICATE_PASSWORD hold the certificate.
# Without them (a pull request from elsewhere) the signature is only good for
# this one build.
set -euo pipefail
app="$1"
identity="${2:-}"
if [[ -z "${identity}" ]]; then
  identity=-
  if [[ -n "${MAC_CERTIFICATE:-}" ]]; then
    identity=thuthi-browser
    chain="${RUNNER_TEMP:-${TMPDIR:-/tmp}}/thuthi-browser-sign.keychain-db"
    if [[ ! -e "${chain}" ]]; then
      password="$(openssl rand -hex 16)"
      file="$(mktemp)"
      base64 --decode <<<"${MAC_CERTIFICATE}" >"${file}"
      security create-keychain -p "${password}" "${chain}"
      security set-keychain-settings -lut 21600 "${chain}"
      security unlock-keychain -p "${password}" "${chain}"
      security import "${file}" -k "${chain}" -P "${MAC_CERTIFICATE_PASSWORD}" -f pkcs12 -T /usr/bin/codesign
      rm "${file}"
      security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "${password}" "${chain}" >/dev/null
      # codesign only looks through the list of the user.
      security list-keychains -d user | tr -d '"' | xargs security list-keychains -d user -s "${chain}"
    fi
  fi
fi
codesign --force --deep --sign "${identity}" "${app}"
codesign --verify --deep --strict "${app}"
requirement="$(codesign -d -r- "${app}" 2>/dev/null)"
echo "${requirement}"
if [[ "${identity}" != - ]]; then
  # The same for every version, or every permission would be asked for again.
  wanted="$(cat "$(dirname "${BASH_SOURCE[0]}")/../packaging/mac-requirement.txt")"
  [[ "${requirement}" == "${wanted}" ]] || { echo "not what installed versions were signed with: ${wanted}" >&2; exit 1; }
fi
