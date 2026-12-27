#!/usr/bin/env bash
# Makes the two keys of the releases, once. They stay in signing/, which is not
# in git, and must not be lost:
#   mac.keystore     certificate the Mac app is signed with. macOS ties what the
#                    user allowed (camera, files, keychain) to it, so with another
#                    one every permission is asked for again.
#   update.keystore  Ed25519 key that signs what the browser updates itself to.
#                    Without it installed browsers take no more updates.
# (The names are those the nightly backup of this PC looks for.)
# The build on GitHub signs the Mac app, so it needs the first one:
#   scripts/make-signing-keys.sh --github
# The second one stays here: nobody who gets into GitHub can send out an update.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
umask 077
mkdir -p signing

if [[ ! -e signing/mac.keystore ]]; then
  work="$(mktemp -d)"
  trap 'rm -rf "${work}"' EXIT
  cat > "${work}/certificate.cnf" <<CNF
[req]
distinguished_name = name
x509_extensions = use
prompt = no
[name]
CN = thuthi-browser
[use]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
CNF
  openssl req -x509 -newkey rsa:2048 -nodes -days 10950 -config "${work}/certificate.cnf" \
    -keyout "${work}/key.pem" -out "${work}/certificate.pem" 2>/dev/null
  password="$(openssl rand -hex 16)"
  # `security` on macOS cannot read what OpenSSL 3 writes by default.
  openssl pkcs12 -export -legacy -inkey "${work}/key.pem" -in "${work}/certificate.pem" \
    -name thuthi-browser -out signing/mac.keystore -passout "pass:${password}"
  echo "macPassword=${password}" > signing/signing.properties
  echo "made signing/mac.keystore"
fi

if [[ ! -e signing/update.keystore ]]; then
  openssl genpkey -algorithm ed25519 -out signing/update.keystore
  echo "made signing/update.keystore"
fi

echo "public key of the updates (host/views/updater.cpp):"
openssl pkey -in signing/update.keystore -pubout -outform DER | tail -c 32 | base64

if [[ "${1:-}" == --github ]]; then
  base64 -w0 signing/mac.keystore | gh secret set MAC_CERTIFICATE
  sed -n 's/^macPassword=//p' signing/signing.properties | tr -d '\n' | gh secret set MAC_CERTIFICATE_PASSWORD
fi
