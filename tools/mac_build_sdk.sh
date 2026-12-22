#!/usr/bin/env bash
# Builds and installs the ReXGlue SDK on macOS (Apple Silicon or Intel).
# Prerequisites: Xcode Command Line Tools (AppleClang 16+) or Homebrew LLVM (clang 18+),
# cmake, ninja, and Vulkan/MoltenVK (brew install molten-vk vulkan-loader or LunarG Vulkan SDK).
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${REXGLUE_SDK:-$HERE/../rexglue-sdk}"
ARCH_RAW="$(uname -m)"
if [ "$ARCH_RAW" = "arm64" ]; then
  PRESET="macos-arm64"
else
  PRESET="macos-amd64"
fi

echo "[$(date +%H:%M:%S)] Building ReXGlue SDK ($PRESET) in $SDK"
cd "$SDK"
rm -rf "out/build/$PRESET"
cmake --preset "$PRESET" \
  -DREXGLUE_USE_VULKAN=ON \
  -DREXGLUE_ENABLE_TRACY=OFF \
  "$@"
cmake --build "out/build/$PRESET" --config Release --target install --parallel "$(sysctl -n hw.ncpu)"
echo "[$(date +%H:%M:%S)] MACOS-SDK-BUILD-OK -> $SDK/out/install/$PRESET"
