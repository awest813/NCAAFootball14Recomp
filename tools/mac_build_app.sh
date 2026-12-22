#!/usr/bin/env bash
# Runs rexglue codegen and builds ncaafootball14 (Release) on macOS.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${REXGLUE_SDK:-$HERE/../rexglue-sdk}"
ARCH_RAW="$(uname -m)"
if [ "$ARCH_RAW" = "arm64" ]; then
  SDK_PRESET="macos-arm64"
  APP_PRESET="macos-arm64-release"
else
  SDK_PRESET="macos-amd64"
  APP_PRESET="macos-amd64-release"
fi

SDK_INSTALL="$SDK/out/install/$SDK_PRESET"
if [ ! -x "$SDK_INSTALL/bin/rexglue" ]; then
  echo "SDK not found at $SDK_INSTALL — run tools/mac_build_sdk.sh first." >&2
  exit 1
fi

cd "$HERE"
if [ ! -f "assets/game/default.xex" ]; then
  echo "Missing assets/game/default.xex. Extract your NCAA Football 14 disc ISO first." >&2
  exit 1
fi

echo "[$(date +%H:%M:%S)] Running rexglue codegen..."
"$SDK_INSTALL/bin/rexglue" codegen ncaafootball14_manifest.toml

echo "[$(date +%H:%M:%S)] Configuring and building ($APP_PRESET)..."
cmake --preset "$APP_PRESET" -DCMAKE_PREFIX_PATH="$SDK_INSTALL" "$@"
cmake --build "out/build/$APP_PRESET" --target ncaafootball14 --parallel "$(sysctl -n hw.ncpu)"

# Stage librexruntime.dylib beside the binary for direct execution out of build dir.
if [ -f "$SDK_INSTALL/lib/librexruntime.dylib" ]; then
  cp -f "$SDK_INSTALL/lib/librexruntime.dylib" "out/build/$APP_PRESET/"
fi

echo "[$(date +%H:%M:%S)] MACOS-APP-BUILD-OK -> $HERE/out/build/$APP_PRESET/ncaafootball14"
