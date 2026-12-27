#!/usr/bin/env bash
# Publishes the version in VERSION, for every platform at once:
#   scripts/release.sh <file with what is new>
# GitHub builds and tests exactly this commit and puts the desktop packages into
# a draft of the release. The Android app is built here and update.json is signed
# here: the keys for both (android/signing.*, signing/update.keystore) are on
# this PC only. So nobody can send an update to the users with nothing but the
# GitHub account.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
notes="$(realpath "${1:?which file says what is new?}")"
repo="whquddn55/thuthi-browser"
version="$(tr -d '[:space:]' <VERSION)"
tag="v${version}"
out="releases/${tag}"
die() { echo "release: $*" >&2; exit 1; }

# Another key would make updates impossible for everyone who has the app.
[[ -e android/signing.keystore && -e signing/update.keystore ]] || die "the keys are not here"
[[ -z "$(git status --porcelain)" ]] || die "there are changes that are not committed"
commit="$(git rev-parse HEAD)"
[[ -n "$(git branch -r --contains "${commit}")" ]] || die "this commit is not on GitHub"
! gh api "repos/${repo}/git/ref/tags/${tag}" >/dev/null 2>&1 || die "${tag} is already out; VERSION needs another number"
draft() { gh api "repos/${repo}/releases" --jq ".[] | select(.draft and .tag_name == \"${tag}\" and .target_commitish == \"${commit}\") | $1"; }
if [[ -z "$(draft .id)" ]]; then
  gh workflow run build -R "${repo}" --ref "$(git branch --show-current)" -f release=true
  echo "GitHub builds and tests ${commit}. That takes about 20 minutes."
  sleep 20
  run="$(gh api "repos/${repo}/actions/workflows/build.yml/runs?head_sha=${commit}&event=workflow_dispatch" --jq '.workflow_runs[0].id')"
  while [[ "$(gh api "repos/${repo}/actions/runs/${run}" --jq .status)" != completed ]]; do sleep 30; done
  [[ -n "$(draft .id)" ]] || die "the build did not make it: https://github.com/${repo}/actions/runs/${run}"
fi

rm -rf "${out}"
mkdir -p "${out}"
scripts/build-android.sh release
cp releases/thuthi-browser-release-arm64-v8a.apk "${out}/thuthi-browser-android.apk"
cp releases/thuthi-browser-release-x86_64.apk "${out}/thuthi-browser-android-x64.apk"
draft '.assets[] | [.name, .digest, .size] | @tsv' >"${out}/packages"

node --input-type=module - "${out}" "${version}" "${repo}" <<'JS'
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
const [out, version, repo] = process.argv.slice(2);
const files = {
  'linux-x64': 'thuthi-browser-linux64.tar.gz',
  'windows-x64': 'thuthi-browser-windows64.zip',
  'macos-arm64': 'thuthi-browser-macos-arm64.zip',
  'macos-x64': 'thuthi-browser-macos-x64.zip',
  'android-arm64': 'thuthi-browser-android.apk',
  'android-x64': 'thuthi-browser-android-x64.apk',
};
const releases = `https://github.com/${repo}/releases`;
const about = { version, page: `${releases}/tag/v${version}`, files: {} };
const packages = new Map(fs.readFileSync(path.join(out, 'packages'), 'utf8').trim().split('\n').map((line) => {
  const [name, digest, size] = line.split('\t');
  return [name, { size: Number(size), sha256: digest.replace(/^sha256:/, '') }];
}));
for (const name of ['thuthi-browser-android.apk', 'thuthi-browser-android-x64.apk']) {
  const bytes = fs.readFileSync(path.join(out, name));
  packages.set(name, { size: bytes.length, sha256: crypto.createHash('sha256').update(bytes).digest('hex') });
}
for (const name of [...Object.values(files), 'install.sh', 'thuthi-browser-windows-setup.exe', 'thuthi-browser-macos-arm64.dmg', 'thuthi-browser-macos-x64.dmg']) {
  const { size, sha256 } = packages.get(name) ?? {};
  if (!(size > 0) || !/^[0-9a-f]{64}$/.test(sha256)) throw new Error(`${name} is missing`);
}
for (const [platform, name] of Object.entries(files)) {
  about.files[platform] = { url: `${releases}/download/v${version}/${name}`, ...packages.get(name) };
}
const data = JSON.stringify(about);
const key = crypto.createPrivateKey(fs.readFileSync('signing/update.keystore'));
const signature = crypto.sign(null, Buffer.from(data), key);

// The browsers out there only believe the key they were built with.
for (const source of ['host/views/updater.cpp', 'android/app/src/main/java/kr/thuthi/browser/Updater.kt']) {
  const known = fs.readFileSync(source, 'utf8').match(/"([A-Za-z0-9+/]{43}=)"/)[1];
  const der = Buffer.concat([Buffer.from('302a300506032b6570032100', 'hex'), Buffer.from(known, 'base64')]);
  const publicKey = crypto.createPublicKey({ key: der, format: 'der', type: 'spki' });
  if (!crypto.verify(null, Buffer.from(data), publicKey, signature)) throw new Error(`${source} knows another key`);
}
fs.writeFileSync(path.join(out, 'update.json'), JSON.stringify({ data, signature: signature.toString('base64') }));
JS
rm "${out}/packages"
ls -lh "${out}"

# Hidden until everything is there: from then on the browsers look into it.
gh release upload "${tag}" -R "${repo}" --clobber "${out}"/*
gh api -X PATCH "repos/${repo}/releases/$(draft .id)" -F draft=false -f make_latest=true -F body=@"${notes}" --jq .html_url
