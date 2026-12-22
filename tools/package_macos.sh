#!/usr/bin/env bash
# Packages a self-contained "NCAA Football 14.app" bundle and compressed .dmg on macOS.
# Usage: tools/package_macos.sh <build dir> <sdk lib dir> [out dir]
set -euo pipefail

BUILD="${1:?build dir}"
SDKLIB="${2:?sdk lib dir}"
OUT="${3:-$PWD}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="$(uname -m)"
VERSION="$(sed -n 's/^project(ncaafootball14 VERSION \([^ ]*\).*/\1/p' "$HERE/CMakeLists.txt")"
VERSION="${VERSION:-0.1.1}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

APP="$WORK/NCAA Football 14.app"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Frameworks" "$APP/Contents/Resources/vulkan/icd.d"

# Main binary + SDK runtime & Xenos GPU plugin.
cp "$BUILD/ncaafootball14" "$APP/Contents/MacOS/"
for lib in librexruntime.dylib librexgpu-xenos.dylib libTracyClient.dylib; do
  if [ -f "$BUILD/$lib" ]; then
    cp -L "$BUILD/$lib" "$APP/Contents/Frameworks/"
  elif [ -f "$SDKLIB/$lib" ]; then
    cp -L "$SDKLIB/$lib" "$APP/Contents/Frameworks/"
  fi
done
# Also stage the GPU plugin beside the executable where LoadGpuPlugin looks.
if [ -f "$APP/Contents/Frameworks/librexgpu-xenos.dylib" ]; then
  cp -f "$APP/Contents/Frameworks/librexgpu-xenos.dylib" "$APP/Contents/MacOS/"
fi

# Bundle Vulkan loader + MoltenVK if available (Vulkan SDK or Homebrew).
for search_dir in "${VULKAN_SDK:-}/lib" /opt/homebrew/lib /usr/local/lib; do
  [ -d "$search_dir" ] || continue
  for vklib in libvulkan.1.dylib libMoltenVK.dylib; do
    if [ -f "$search_dir/$vklib" ] && [ ! -f "$APP/Contents/Frameworks/$vklib" ]; then
      cp -L "$search_dir/$vklib" "$APP/Contents/Frameworks/$vklib"
    fi
  done
done

if [ -f "$APP/Contents/Frameworks/libMoltenVK.dylib" ]; then
  cat > "$APP/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json" <<'EOF'
{
    "file_format_version" : "1.0.0",
    "ICD": {
        "library_path": "../../../Frameworks/libMoltenVK.dylib",
        "api_version" : "1.2.0",
        "is_portability_driver" : true
    }
}
EOF
fi

# Generate Info.plist from template.
sed "s/@PROJECT_VERSION@/$VERSION/g" "$HERE/packaging/macos/Info.plist.in" > "$APP/Contents/Info.plist"

# Generate AppIcon.icns from the 512x512 PNG using macOS sips + iconutil.
ICON_SRC="$HERE/packaging/icon/ncaafootball14_512.png"
if [ -f "$ICON_SRC" ] && command -v sips >/dev/null 2>&1 && command -v iconutil >/dev/null 2>&1; then
  ICONSET="$WORK/AppIcon.iconset"
  mkdir -p "$ICONSET"
  for sz in 16 32 128 256 512; do
    sips -z "$sz" "$sz" "$ICON_SRC" --out "$ICONSET/icon_${sz}x${sz}.png" >/dev/null
    sz2=$((sz * 2))
    if [ "$sz2" -le 512 ]; then
      sips -z "$sz2" "$sz2" "$ICON_SRC" --out "$ICONSET/icon_${sz}x${sz}@2x.png" >/dev/null
    fi
  done
  iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"
fi

# Include license notice.
cp "$HERE/LICENSE" "$APP/Contents/Resources/LICENSE.txt"

# Ad-hoc sign so Apple Silicon Gatekeeper allows local execution.
if command -v codesign >/dev/null 2>&1; then
  codesign --force --deep --sign - "$APP"
fi

# Package into a compressed DMG.
mkdir -p "$OUT"
DMG="$OUT/NCAAFootball14-macos-${ARCH}.dmg"
rm -f "$DMG"
if command -v hdiutil >/dev/null 2>&1; then
  STAGING="$WORK/dmg"
  mkdir -p "$STAGING"
  cp -R "$APP" "$STAGING/"
  ln -s /Applications "$STAGING/Applications"
  hdiutil create -volname "NCAA Football 14" -srcfolder "$STAGING" -ov -format UDZO "$DMG"
  if command -v shasum >/dev/null 2>&1; then
    (cd "$OUT" && shasum -a 256 "$(basename "$DMG")" > "$(basename "$DMG").sha256")
  fi
  ls -la "$DMG"
else
  echo "hdiutil not found; copied .app to $OUT/NCAA Football 14.app"
  rm -rf "$OUT/NCAA Football 14.app"
  cp -R "$APP" "$OUT/"
fi
