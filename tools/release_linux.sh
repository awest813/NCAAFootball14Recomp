#!/usr/bin/env bash
# Builds the release AppImage inside an Ubuntu 22.04 container, so the result
# runs on any distribution with glibc 2.35 or newer. Needs docker.
set -euo pipefail
command -v docker >/dev/null 2>&1 || { echo "docker is required to build the Ubuntu 22.04 release AppImage" >&2; exit 1; }
SDK_SRC="$(cd "${1:?sdk source dir}" && pwd)"
APP_SRC="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(mkdir -p "${2:-$APP_SRC/dist}" && cd "${2:-$APP_SRC/dist}" && pwd)"
UPLOAD_TAG="${RELEASE_TAG:-${3:-}}"
[ -d "$APP_SRC/generated/default" ] || { echo "generated/default is missing; run rexglue codegen first"; exit 1; }
JOBS="${JOBS:-$(nproc)}"
# The instruction-set level for the release. The SDK preset says x86-64-v3
# (AVX2); v2 (SSE4.2) reaches nearly every PC still in use.
MARCH="${RELEASE_MARCH:-x86-64-v2}"

docker run --rm -e JOBS="$JOBS" -e MARCH="$MARCH" \
  -v "$SDK_SRC:/src/sdk:ro" -v "$APP_SRC:/src/app:ro" -v "$OUT:/out" \
  ubuntu:22.04 bash -euo pipefail -c '
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends ca-certificates curl gnupg lsb-release software-properties-common \
      ninja-build pkg-config python3 python3-pip git patchelf binutils file libfuse2 \
      libvulkan-dev libwayland-dev libxkbcommon-dev libx11-dev libx11-xcb-dev libxcb1-dev libxext-dev libxrandr-dev libxi-dev \
      libxcursor-dev libxinerama-dev libxfixes-dev libxss-dev libxtst-dev libgl-dev libegl-dev libgles2-mesa-dev \
      libdrm-dev libgbm-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libsndio-dev libjack-dev libaudio-dev \
      libdecor-0-dev libdbus-1-dev libudev-dev libibus-1.0-dev liburing-dev >/dev/null
    curl -sSL https://apt.llvm.org/llvm.sh | bash -s -- 20 >/dev/null
    # The SDK is C++23 and needs a newer standard library than 22.04 ships; GCC
    # 13 provides it and its libstdc++ is bundled into the AppImage.
    add-apt-repository -y ppa:ubuntu-toolchain-r/test >/dev/null
    apt-get install -y -qq --no-install-recommends g++-13 libstdc++-13-dev >/dev/null
    pip3 install -q "cmake>=3.28"
    # The trees are mounted read-only, and the SDK writes its libraries into
    # its own source tree, so build from a private copy of it.
    mkdir -p /work/sdk-src
    tar -C /src/sdk --exclude=./out --exclude=./.git -cf - . | tar -C /work/sdk-src -xf -
    cmake -S /work/sdk-src -B /work/sdk --preset linux-amd64 -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
      -DCMAKE_C_FLAGS="-march=$MARCH" -DCMAKE_CXX_FLAGS="-march=$MARCH" \
      -DCMAKE_INSTALL_PREFIX=/work/sdk-install -DREXGLUE_ENABLE_TRACY=OFF >/dev/null
    cmake --build /work/sdk --config Release --target install --parallel "$JOBS"
    cmake -S /src/app -B /work/app --preset linux-amd64-release -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
      -DCMAKE_PREFIX_PATH=/work/sdk-install \
      -DCMAKE_C_FLAGS="-march=$MARCH" -DCMAKE_CXX_FLAGS="-march=$MARCH" >/dev/null
    cmake --build /work/app --target ncaafootball14 --parallel "$JOBS"
    curl -sSL -o /work/appimagetool https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
    chmod +x /work/appimagetool
    mkdir -p /work/pkg-src
    cp -r /src/app/tools /src/app/packaging /work/pkg-src/
    EXTRA_LIBS="/usr/lib/x86_64-linux-gnu/libstdc++.so.6 /usr/lib/x86_64-linux-gnu/libgcc_s.so.1" \
      LICENSE_FILE="$([ -f /src/app/LICENSE ] && echo /src/app/LICENSE || echo /work/sdk-src/LICENSE)" \
      APPIMAGETOOL="/work/appimagetool --appimage-extract-and-run" /work/pkg-src/tools/package_linux.sh /work/app /work/sdk-install/lib /out
  '
ls -la "$OUT"/NCAAFootball14-*.AppImage
if [ -n "$UPLOAD_TAG" ]; then
  command -v gh >/dev/null 2>&1 || { echo "gh CLI not found; cannot upload to $UPLOAD_TAG" >&2; exit 1; }
  REPO_ARGS=()
  REPO="${RELEASE_REPO:-$(git -C "$APP_SRC" remote get-url origin 2>/dev/null | sed -nE 's#.*github\.com[:/]([^/]+/[^/.]+)(\.git)?$#\1#p')}"
  [ -n "$REPO" ] && REPO_ARGS=(-R "$REPO")
  gh release upload "${REPO_ARGS[@]}" "$UPLOAD_TAG" "$OUT"/NCAAFootball14-*.AppImage "$OUT"/NCAAFootball14-*.AppImage.sha256 --clobber
fi
