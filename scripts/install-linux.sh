#!/usr/bin/env bash
# Puts thuthi-browser into the list of programs of this user. It stays in this
# folder, so move the folder first and run this again after moving it.
#   ./install.sh [--remove]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
entry="$data/applications/thuthi-browser.desktop"
icon="$data/icons/hicolor/scalable/apps/thuthi-browser.svg"
if [ "${1:-}" = --remove ]; then
  rm -f "$entry" "$icon"
  echo "프로그램 목록에서 지웠습니다. 폴더는 그대로입니다: $here"
  exit
fi
mkdir -p "$(dirname "$entry")" "$(dirname "$icon")"
cp "$here/thuthi-browser.svg" "$icon"
cat > "$entry" <<EOF
[Desktop Entry]
Type=Application
Name=thuthi-browser
Name[ko]=뚜띠 브라우저
Exec="$here/thuthi_browser_views" %U
Icon=thuthi-browser
Categories=Network;WebBrowser;
MimeType=text/html;x-scheme-handler/http;x-scheme-handler/https;
StartupNotify=false
StartupWMClass=thuthi-browser
EOF
update-desktop-database "$(dirname "$entry")" 2>/dev/null || true
echo "프로그램 목록에 '뚜띠 브라우저'를 넣었습니다."
