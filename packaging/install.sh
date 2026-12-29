#!/bin/sh
# Installs thuthi-browser for this user on macOS or Linux, or brings it up to date:
#   curl -fsSL https://github.com/whquddn55/thuthi-browser/releases/latest/download/install.sh | sh
# On Linux it is also in the archive, and then installs what is next to it.
#   ./install.sh --remove     takes it away again; bookmarks and settings stay
#
# On a Mac this is the way without a warning: what a browser downloads gets a
# mark, and macOS stops marked programs that were not paid to be certified.
# After this the browser keeps itself up to date, always in the same place. What
# it may do (firewall, AppArmor, privacy settings) is remembered for that place.
set -eu
RELEASES="${THB_RELEASES:-https://github.com/whquddn55/thuthi-browser/releases/latest/download}"
say() { printf '%s\n' "$*"; }
die() { say "thuthi-browser 설치: $*" >&2; exit 1; }

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

runs() { pgrep -f "^$1/" >/dev/null 2>&1; }
not_running() {
  runs "$1" || return 0
  say "브라우저가 켜져 있습니다. 닫으면 이어서 설치합니다."
  i=0
  while runs "$1"; do
    i=$((i + 1))
    [ "$i" -le 600 ] || die "브라우저를 닫고 다시 실행해 주세요"
    sleep 0.5
  done
}

if [ "$(uname -s)" = Darwin ]; then
  app="/Applications/thuthi-browser.app"
  [ -w /Applications ] || { mkdir -p "$HOME/Applications"; app="$HOME/Applications/thuthi-browser.app"; }
  if [ "${1:-}" = --remove ]; then
    not_running "$app"
    rm -rf "$app" "$(dirname "$app")/.thuthi-browser.app.update"
    say "지웠습니다. 즐겨찾기와 설정은 남아 있습니다."
    exit
  fi
  # Rosetta says x86_64, so ask for the processor itself.
  arch=x64
  [ "$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" = 1 ] && arch=arm64
  say "받는 중입니다."
  curl -fL --progress-bar -o "$work/app.zip" "$RELEASES/thuthi-browser-macos-$arch.zip" || die "받지 못했습니다"
  ditto -x -k "$work/app.zip" "$work/new"
  codesign --verify --deep --strict "$work/new/thuthi-browser.app" || die "받은 파일이 올바르지 않습니다"
  not_running "$app"
  rm -rf "$app"
  mv "$work/new/thuthi-browser.app" "$app"
  xattr -dr com.apple.quarantine "$app" 2>/dev/null || true
  say "설치했습니다: $app"
  [ -n "${THB_NO_START:-}" ] || open "$app"
  exit
fi

[ "$(uname -s)-$(uname -m)" = Linux-x86_64 ] || die "이 컴퓨터용은 없습니다 (리눅스 64비트와 Mac만)"
app="$HOME/.local/opt/thuthi-browser"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
entry="$data/applications/thuthi-browser.desktop"
icon="$data/icons/hicolor/scalable/apps/thuthi-browser.svg"
armor=/etc/apparmor.d/thuthi-browser
if [ "${1:-}" = --remove ]; then
  not_running "$app"
  rm -rf "$app" "$HOME/.local/opt/.thuthi-browser.update"
  rm -f "$entry" "$icon"
  [ ! -e "$armor" ] || say "샌드박스 허용은 이 명령으로 지웁니다: sudo rm $armor"
  say "지웠습니다. 즐겨찾기와 설정은 남아 있습니다."
  exit
fi

here="$(cd "$(dirname "$0")" 2>/dev/null && pwd || echo /)"
if [ -x "$here/thuthi_browser_views" ] && [ "$here" != "$app" ]; then
  cp -R "$here" "$work/thuthi-browser"
elif [ "$here" != "$app" ]; then
  say "받는 중입니다."
  curl -fL --progress-bar -o "$work/app.tar.gz" "$RELEASES/thuthi-browser-linux64.tar.gz" || die "받지 못했습니다"
  tar -xzf "$work/app.tar.gz" -C "$work"
fi
if [ -d "$work/thuthi-browser" ]; then
  sh "$work/thuthi-browser/get-codecs.sh" ||
    say "영상 재생에 필요한 부품을 지금은 받지 못했습니다. 브라우저를 켜면 다시 받습니다."
  not_running "$app"
  mkdir -p "$(dirname "$app")"
  rm -rf "$app"
  mv "$work/thuthi-browser" "$app"
fi

mkdir -p "$(dirname "$entry")" "$(dirname "$icon")"
cp "$app/thuthi-browser.svg" "$icon"
cat > "$entry" <<DESKTOP
[Desktop Entry]
Type=Application
Name=thuthi-browser
Name[ko]=뚜띠 브라우저
Exec="$app/thuthi_browser_views" %U
Icon=thuthi-browser
Categories=Network;WebBrowser;
MimeType=text/html;x-scheme-handler/http;x-scheme-handler/https;
StartupNotify=false
StartupWMClass=thuthi-browser
DESKTOP
update-desktop-database "$(dirname "$entry")" 2>/dev/null || true
say "설치했습니다. 프로그램 목록의 '뚜띠 브라우저'를 여세요."

# Ubuntu since 23.10 only lets programs it knows by their place run pages in a
# sandbox. Once said, it holds for every later version.
if [ "$(cat /proc/sys/kernel/apparmor_restrict_unprivileged_userns 2>/dev/null || echo 0)" = 1 ] &&
  ! grep -qsF "\"$app/thuthi_browser_views\"" "$armor"; then
  cat > "$work/armor" <<ARMOR
abi <abi/4.0>,
include <tunables/global>
profile thuthi-browser "$app/thuthi_browser_views" flags=(unconfined) {
  userns,
  include if exists <local/thuthi-browser>
}
ARMOR
  say "이 우분투에서 웹페이지를 샌드박스 안에서 열려면 허용이 한 번 필요합니다. 컴퓨터 비밀번호를 물을 수 있습니다."
  if sudo install -m 644 "$work/armor" "$armor" && sudo apparmor_parser -r "$armor"; then
    say "허용했습니다. 업데이트해도 그대로 남습니다."
  else
    say "허용하지 못했습니다. 브라우저는 열리지만 샌드박스 없이 돕니다. 나중에 이 설치를 다시 하면 됩니다."
  fi
fi
