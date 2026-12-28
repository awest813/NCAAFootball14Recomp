#!/usr/bin/env bash
# One-command Linux setup, preflight check, ISO auto-finder, and builder
# for NCAA Football 14 Recompiled. You only need your own NCAA Football 14 (.iso).
#
# Usage:
#   ./tools/linux_setup.sh                                          # auto-finds .iso, builds SDK + app
#   ./tools/linux_setup.sh "/path/to/NCAA Football 14 (USA).iso"    # explicit ISO path
#   ./tools/linux_setup.sh --check-only                             # check toolchain without building
#   ./tools/linux_setup.sh --rebuild-sdk                            # force clean SDK rebuild
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${REXGLUE_SDK:-$HERE/../rexglue-sdk}"
EXPECTED_SHA1="f2d268ae652c92bb5650a7d9c2d227f325a409c7"
ISO=""
CHECK_ONLY=0
REBUILD_SDK=0
JOBS="${JOBS:-$(nproc)}"

while [ $# -gt 0 ]; do
  case "$1" in
    --check-only) CHECK_ONLY=1; shift ;;
    --rebuild-sdk) REBUILD_SDK=1; shift ;;
    --sdk) SDK="${2:?--sdk requires a directory}"; shift 2 ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *)
      if [ -z "$ISO" ]; then ISO="$1"; shift
      else echo "Unknown argument: $1" >&2; exit 2; fi ;;
  esac
done

ARCH="$(uname -m)"
if [ "$ARCH" = "aarch64" ] || [ "$ARCH" = "arm64" ]; then
  SDK_PRESET="linux-arm64"
  APP_PRESET="linux-arm64-release"
else
  SDK_PRESET="linux-amd64"
  APP_PRESET="linux-amd64-release"
fi

# Pick the newest Clang available (Clang 19+ required on libstdc++-14 distros like Ubuntu 24.04).
CC_BIN="${CC:-}"
CXX_BIN="${CXX:-}"
if [ -z "$CC_BIN" ] || [ -z "$CXX_BIN" ]; then
  for ver in 20 19 ""; do
    c="clang${ver:+-$ver}"
    cxx="clang++${ver:+-$ver}"
    if command -v "$c" >/dev/null 2>&1 && command -v "$cxx" >/dev/null 2>&1; then
      CC_BIN="$c"; CXX_BIN="$cxx"; break
    fi
  done
fi

echo "=== NCAA Football 14 Recompiled - Linux Setup & Preflight ==="
MISSING=0
for tool in git cmake ninja python3; do
  if command -v "$tool" >/dev/null 2>&1; then
    echo "  [OK]   $tool: $(command -v "$tool")"
  else
    echo "  [MISS] $tool not found on PATH"
    MISSING=1
  fi
done
if [ -n "$CC_BIN" ] && [ -n "$CXX_BIN" ]; then
  echo "  [OK]   compiler: $CC_BIN / $CXX_BIN ($("$CXX_BIN" --version | head -n1))"
else
  echo "  [MISS] clang / clang++ (19+) not found on PATH"
  MISSING=1
fi

if [ "$MISSING" != "0" ]; then
  echo ""
  echo "Install missing dependencies first:"
  echo "  Ubuntu/Debian: sudo apt install clang-19 lld-19 ninja-build cmake git python3 pkg-config libvulkan-dev libwayland-dev libxkbcommon-dev libx11-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libdbus-1-dev libudev-dev"
  echo "  Fedora:        sudo dnf install clang lld ninja-build cmake git python3 pkgconf-pkg-config vulkan-loader-devel wayland-devel libxkbcommon-devel libX11-devel alsa-lib-devel pipewire-devel dbus-devel systemd-devel"
  echo "  Arch/SteamOS:  sudo pacman -S clang lld ninja cmake git python vulkan-headers vulkan-icd-loader wayland libxkbcommon libx11 pipewire"
  exit 1
fi

XEX="$HERE/assets/game/default.xex"
if [ ! -f "$XEX" ] && [ -z "$ISO" ]; then
  for d in "$HERE" "$HOME/Downloads" "$HOME/Desktop" "$HOME/Games" /run/media/mmcblk0p1 /run/media/*; do
    [ -d "$d" ] || continue
    found="$(find "$d" -maxdepth 2 -type f -iname '*NCAA*14*.iso' 2>/dev/null | head -n1 || true)"
    if [ -n "$found" ]; then ISO="$found"; break; fi
  done
fi

if [ -f "$XEX" ]; then
  sha="$(sha1sum "$XEX" | awk '{print $1}')"
  if [ "$sha" = "$EXPECTED_SHA1" ]; then
    echo "  [OK]   assets/game/default.xex verified (base disc 0.0.0.2)"
  else
    echo "  [WARN] assets/game/default.xex SHA-1=$sha (expected $EXPECTED_SHA1)"
  fi
elif [ -n "$ISO" ]; then
  echo "  [OK]   Disc ISO: $ISO"
else
  echo "  [WARN] assets/game/default.xex not found (pass your .iso path to extract automatically)"
fi

if [ "$CHECK_ONLY" = "1" ]; then
  echo "Preflight passed!"
  exit 0
fi

# 1. Clone SDK if missing
if [ ! -f "$SDK/CMakeLists.txt" ]; then
  echo "[1/4] Cloning awest813/rexglue-sdk (ncaa14)..."
  git clone -b ncaa14 https://github.com/awest813/rexglue-sdk.git "$SDK"
fi

# 2. Extract ISO if default.xex is missing
if [ ! -f "$XEX" ] && [ ! -f "$HERE/generated/default/sources.cmake" ]; then
  [ -n "$ISO" ] || { echo "Missing assets/game/default.xex. Pass your .iso: ./tools/linux_setup.sh \"/path/to/NCAA Football 14 (USA).iso\"" >&2; exit 1; }
  echo "[2/4] Extracting ISO into $HERE/assets/game..."
  python3 "$HERE/tools/extract_iso.py" "$ISO" "$HERE/assets/game"
  sha="$(sha1sum "$XEX" | awk '{print $1}')"
  if [ "$sha" != "$EXPECTED_SHA1" ]; then
    echo "Extracted default.xex SHA-1 ($sha) does not match base disc 0.0.0.2 ($EXPECTED_SHA1)." >&2
    exit 1
  fi
fi

# 3. Build SDK if needed
SDK_INST="$SDK/out/install/$SDK_PRESET"
if [ "$REBUILD_SDK" = "1" ] || [ ! -x "$SDK_INST/bin/rexglue" ]; then
  echo "[3/4] Building and installing ReXGlue SDK ($SDK_PRESET, -j$JOBS)..."
  cmake -S "$SDK" --preset "$SDK_PRESET" \
    -DCMAKE_C_COMPILER="$CC_BIN" -DCMAKE_CXX_COMPILER="$CXX_BIN" \
    -DREXGLUE_ENABLE_TRACY=OFF
  cmake --build "$SDK/out/build/$SDK_PRESET" --config Release --target install --parallel "$JOBS"
else
  echo "[3/4] ReXGlue SDK already installed at $SDK_INST (pass --rebuild-sdk to rebuild)."
fi

# 4. Codegen + App build
cd "$HERE"
if [ ! -f "generated/default/sources.cmake" ]; then
  echo "[4/4] Running rexglue codegen..."
  "$SDK_INST/bin/rexglue" codegen ncaafootball14_manifest.toml
fi
echo "[4/4] Building ncaafootball14 ($APP_PRESET, -j$JOBS)..."
cmake --preset "$APP_PRESET" \
  -DCMAKE_C_COMPILER="$CC_BIN" -DCMAKE_CXX_COMPILER="$CXX_BIN" \
  -DCMAKE_PREFIX_PATH="$SDK_INST"
cmake --build "out/build/$APP_PRESET" --target ncaafootball14 --parallel "$JOBS"

echo ""
echo "Done! Run: ./out/build/$APP_PRESET/ncaafootball14"
