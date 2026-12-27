#!/usr/bin/env bash
# For scripts/try-update.mjs on a build machine: whether what the user allowed
# the app survives the update.
#   scripts/mac-permission.sh <app> before|after
# "before" writes down that the microphone is allowed, the way macOS does after
# asking (needs a machine to throw away: it changes the list of the system).
# Then the app itself is asked whether it may use the microphone.
set -euo pipefail
app="$1"
work="${RUNNER_TEMP:-/tmp}"
probe="${work}/thb-probe.dylib"
ask() {
  rm -f "${work}/thb-said"
  open -W -n -g --env DYLD_INSERT_LIBRARIES="${probe}" --env THB_SAID="${work}/thb-said" "${app}"
  cat "${work}/thb-said"
}
build() { codesign -dvvv "${app}" 2>&1 | sed -n 's/^CDHash=//p'; }

if [[ "$2" == before ]]; then
  cat >"${work}/thb-probe.m" <<'CODE'
#import <AVFoundation/AVFoundation.h>
__attribute__((constructor)) static void Say(void) {
  const char* file = getenv("THB_SAID");
  if (!file) return;
  FILE* out = fopen(file, "w");
  fprintf(out, "%ld", (long)[AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]);
  fclose(out);
  _exit(0);
}
CODE
  clang -dynamiclib -fobjc-arc "${work}/thb-probe.m" -framework Foundation -framework AVFoundation -o "${probe}"
  codesign -d -r- "${app}" 2>/dev/null | sed -n 's/^designated => //p' | csreq -r- -b "${work}/thb-requirement"
  requirement="$(xxd -p "${work}/thb-requirement" | tr -d '\n')"
  for list in "${HOME}/Library/Application Support/com.apple.TCC/TCC.db" "/Library/Application Support/com.apple.TCC/TCC.db"; do
    sudo sqlite3 "${list}" "INSERT OR REPLACE INTO access(service,client,client_type,auth_value,auth_reason,auth_version,csreq,indirect_object_identifier_type,indirect_object_identifier,flags) VALUES('kTCCServiceMicrophone','dev.thuthibrowser.app',0,2,2,1,X'${requirement}',0,'UNUSED',0);" || true
  done
  sudo killall tccd || true
  sleep 2
  build >"${work}/thb-build"
elif [[ "$(build)" == "$(cat "${work}/thb-build")" ]]; then
  echo "the app did not change"
  exit 1
fi
said="$(ask)"
echo "microphone $2 the update: ${said} (3 is allowed), build $(build)"
[[ "${said}" == 3 ]]
