#!/usr/bin/env bash
# Steam Deck & SteamOS helper for NCAA Football 14 Recompiled.
# Installs the AppImage to ~/Applications/NCAAFootball14.AppImage, registers
# the desktop shortcut + icon (ready for "Add a Non-Steam Game" in Steam),
# and optionally pre-extracts your disc .iso so Gaming Mode opens straight to PLAY.
#
# Usage:
#   ./tools/steamdeck_install.sh /path/to/NCAAFootball14-x86_64.AppImage [optional: /path/to/NCAA Football 14 (USA).iso]
set -euo pipefail

APPIMAGE_SRC="${1:?Usage: $0 /path/to/NCAAFootball14-x86_64.AppImage [optional: /path/to/game.iso]}"
ISO_SRC="${2:-}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"

[ -f "$APPIMAGE_SRC" ] || { echo "AppImage not found: $APPIMAGE_SRC" >&2; exit 1; }

APP_DIR="$HOME/Applications"
APP_DST="$APP_DIR/NCAAFootball14.AppImage"
ICON_DIR="$HOME/.local/share/icons/hicolor/256x256/apps"
DESKTOP_DIR="$HOME/.local/share/applications"
DATA_DIR="$HOME/.local/share/ncaafootball14"

mkdir -p "$APP_DIR" "$ICON_DIR" "$DESKTOP_DIR" "$DATA_DIR"
cp -f "$APPIMAGE_SRC" "$APP_DST"
chmod +x "$APP_DST"

if [ -f "$HERE/packaging/linux/ncaafootball14.png" ]; then
  cp -f "$HERE/packaging/linux/ncaafootball14.png" "$ICON_DIR/ncaafootball14.png"
fi

cat > "$DESKTOP_DIR/ncaafootball14.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=NCAA Football 14
Comment=NCAA Football 14 Recompiled (Steam Deck Ready)
Exec=$APP_DST --gpu_plugin=xenos
Icon=ncaafootball14
Terminal=false
Categories=Game;SportsGame;
StartupWMClass=ncaafootball14
EOF
chmod +x "$DESKTOP_DIR/ncaafootball14.desktop"

# Auto-detect ISO in Downloads or Steam Deck microSD if not explicitly passed.
if [ -z "$ISO_SRC" ] && [ ! -f "$DATA_DIR/game/default.xex" ]; then
  for d in "$HOME/Downloads" "$HOME/Desktop" /run/media/mmcblk0p1 /run/media/*; do
    [ -d "$d" ] || continue
    found="$(find "$d" -maxdepth 2 -type f -iname '*NCAA*14*.iso' 2>/dev/null | head -n1 || true)"
    if [ -n "$found" ]; then ISO_SRC="$found"; break; fi
  done
fi

if [ -n "$ISO_SRC" ] && [ -f "$ISO_SRC" ] && [ -f "$HERE/tools/extract_iso.py" ]; then
  echo "Pre-extracting disc ISO '$ISO_SRC' into $DATA_DIR/game..."
  python3 "$HERE/tools/extract_iso.py" "$ISO_SRC" "$DATA_DIR/game"
fi

echo ""
echo "Installed: $APP_DST"
echo "Shortcut:  $DESKTOP_DIR/ncaafootball14.desktop"
echo ""
echo "Next steps on Steam Deck:"
echo "  1. Open Steam (Desktop Mode) -> Games -> Add a Non-Steam Game -> select 'NCAA Football 14'."
echo "  2. Switch back to Gaming Mode and launch NCAA Football 14 (uses built-in gamepad + 60 FPS native 720p + CAS automatically)."
