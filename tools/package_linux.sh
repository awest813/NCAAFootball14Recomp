#!/usr/bin/env bash
# Builds NCAAFootball14-x86_64.AppImage. Needs appimagetool on PATH or in
# APPIMAGETOOL, with its type-2 runtime in APPIMAGE_RUNTIME for offline use.
set -euo pipefail
BUILD="${1:?build dir}"; SDKLIB="${2:?sdk lib dir}"; OUT="${3:-$PWD}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
TOOL="${APPIMAGETOOL:-appimagetool}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
APPDIR="$WORK/AppDir"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/applications" "$APPDIR/usr/share/icons/hicolor/256x256/apps"
cp "$BUILD/ncaafootball14" "$APPDIR/usr/bin/"
# The executable finds these beside itself ($ORIGIN); the GPU plugin is
# loaded from the executable's directory by name.
for lib in librexruntime.so librexgpu-xenos.so libTracyClient.so; do
  if [ -f "$SDKLIB/$lib" ]; then cp "$SDKLIB/$lib" "$APPDIR/usr/bin/"; fi
done
# A newer C++ runtime than the target may have, when the build names one.
for lib in ${EXTRA_LIBS:-}; do cp -L "$lib" "$APPDIR/usr/bin/"; done
strip --strip-unneeded "$APPDIR/usr/bin/"*.so* "$APPDIR/usr/bin/ncaafootball14" 2>/dev/null || true
# The licence travels with every binary distribution; the app's own if it
# has one, else the SDK's, whose terms require the notice.
LICENSE_SRC="${LICENSE_FILE:-$HERE/LICENSE}"
[ -f "$LICENSE_SRC" ] || { echo "no licence file at $LICENSE_SRC; set LICENSE_FILE" >&2; exit 1; }
cp "$LICENSE_SRC" "$APPDIR/LICENSE.txt"
cp "$HERE/packaging/linux/ncaafootball14.desktop" "$APPDIR/"
cp "$HERE/packaging/linux/ncaafootball14.desktop" "$APPDIR/usr/share/applications/"
cp "$HERE/packaging/linux/ncaafootball14.png" "$APPDIR/ncaafootball14.png"
cp "$HERE/packaging/linux/ncaafootball14.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/ncaafootball14.png"
ln -sf ncaafootball14.png "$APPDIR/.DirIcon"
cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:+$LD_LIBRARY_PATH:}$HERE/usr/bin"
# Use Xbox positional button labels (A/B/X/Y) on Steam Deck and avoid Wayland libdecor issues.
export SDL_GAMECONTROLLER_USE_BUTTON_LABELS="${SDL_GAMECONTROLLER_USE_BUTTON_LABELS:-0}"
export SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR="${SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR:-0}"
exec "$HERE/usr/bin/ncaafootball14" --gpu_plugin=xenos "$@"
EOF
chmod +x "$APPDIR/AppRun"
mkdir -p "$OUT"
ARCH="${ARCH:-$(uname -m)}"
APPIMAGE="$OUT/NCAAFootball14-${ARCH}.AppImage"
RUNTIME_ARG=(); [ -n "${APPIMAGE_RUNTIME:-}" ] && RUNTIME_ARG=(--runtime-file "$APPIMAGE_RUNTIME")
ARCH="$ARCH" $TOOL "${RUNTIME_ARG[@]}" "$APPDIR" "$APPIMAGE"
if command -v sha256sum >/dev/null 2>&1; then
  (cd "$OUT" && sha256sum "$(basename "$APPIMAGE")" > "$(basename "$APPIMAGE").sha256")
fi
ls -la "$APPIMAGE"
