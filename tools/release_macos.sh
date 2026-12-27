#!/usr/bin/env bash
# End-to-end macOS release builder (Apple Silicon arm64 or Intel x86_64).
# Builds the SDK, runs rexglue codegen against assets/game/default.xex, builds
# ncaafootball14 (Release), packages NCAAFootball14-macos-<arch>.dmg + .sha256,
# and optionally uploads the artifacts to a GitHub Release.
#
# Usage:
#   ./tools/release_macos.sh                  # build & package into dist/
#   ./tools/release_macos.sh --upload v0.2.0  # build, package, and upload to GitHub release v0.2.0
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${REXGLUE_SDK:-$HERE/../rexglue-sdk}"
OUT="${RELEASE_OUT:-$HERE/dist}"
UPLOAD_TAG="${RELEASE_TAG:-}"
RELEASE_REPO="${RELEASE_REPO:-}"
SKIP_SDK="${SKIP_SDK:-0}"

while [ $# -gt 0 ]; do
  case "$1" in
    --upload)
      UPLOAD_TAG="${2:?--upload requires a release tag (e.g. v0.2.0)}"
      shift 2
      ;;
    --repo)
      RELEASE_REPO="${2:?--repo requires owner/repo}"
      shift 2
      ;;
    --out)
      OUT="${2:?--out requires a directory}"
      shift 2
      ;;
    --skip-sdk)
      SKIP_SDK=1
      shift
      ;;
    -h|--help)
      sed -n '2,10p' "$0"
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

ARCH="$(uname -m)"
if [ "$ARCH" = "arm64" ]; then
  SDK_PRESET="macos-arm64"
  APP_PRESET="macos-arm64-release"
else
  SDK_PRESET="macos-amd64"
  APP_PRESET="macos-amd64-release"
fi

if [ ! -f "$HERE/assets/game/default.xex" ]; then
  echo "Missing $HERE/assets/game/default.xex." >&2
  echo "Extract your NCAA Football 14 disc ISO first:" >&2
  echo "  python3 tools/extract_iso.py \"NCAA Football 14 (USA).iso\" game" >&2
  echo "  mkdir -p assets/game && cp game/default.xex assets/game/" >&2
  exit 1
fi

if [ "$SKIP_SDK" != "1" ]; then
  "$HERE/tools/mac_build_sdk.sh"
fi

"$HERE/tools/mac_build_app.sh"

BUILD_DIR="$HERE/out/build/$APP_PRESET"
SDK_LIB="$SDK/out/install/$SDK_PRESET/lib"
mkdir -p "$OUT"
"$HERE/tools/package_macos.sh" "$BUILD_DIR" "$SDK_LIB" "$OUT"

DMG="$OUT/NCAAFootball14-macos-${ARCH}.dmg"
SHA="${DMG}.sha256"

if [ -n "$UPLOAD_TAG" ]; then
  if ! command -v gh >/dev/null 2>&1; then
    echo "gh CLI not found; install with 'brew install gh' to upload to GitHub Releases." >&2
    exit 1
  fi
  REPO="${RELEASE_REPO:-$(git -C "$HERE" remote get-url origin 2>/dev/null | sed -nE 's#.*github\.com[:/]([^/]+/[^/.]+)(\.git)?$#\1#p')}"
  REPO_ARGS=()
  [ -n "$REPO" ] && REPO_ARGS=(-R "$REPO")
  echo "[$(date +%H:%M:%S)] Uploading $(basename "$DMG") to GitHub release $UPLOAD_TAG${REPO:+ ($REPO)}..."
  FILES=("$DMG")
  [ -f "$SHA" ] && FILES+=("$SHA")
  gh release upload "${REPO_ARGS[@]}" "$UPLOAD_TAG" "${FILES[@]}" --clobber
  echo "[$(date +%H:%M:%S)] Uploaded to release $UPLOAD_TAG."
fi

echo "[$(date +%H:%M:%S)] MACOS-RELEASE-OK -> $DMG"
