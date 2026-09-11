#!/bin/bash
# Re-run codegen, feeding back every "target not in any function" address as a
# declared function start, until the analyser converges.
# The SDK install prefix: REXGLUE_SDK_PREFIX, else the checkout beside this one.
PROJ="$(cd "$(dirname "$0")/.." && pwd)"
SDKBIN="${REXGLUE_SDK_PREFIX:-$PROJ/../rexglue-sdk/out/install/linux-amd64}"
SP="$(dirname "$0")"
EXTRA="$PROJ/ncaa14_analysis_functions.toml"
MANIFEST="$PROJ/ncaafootball14_manifest.toml"

[ -f "$EXTRA" ] || cat > "$EXTRA" <<'EOF'
# Branch targets ReXGlue's flow analysis could not resolve, declared as the
# real function starts. Base image 0.0.0.2 only. Do not hand-edit.

[functions]
EOF

# Make sure the manifest includes it.
command grep -q 'ncaa14_analysis_functions.toml' "$MANIFEST" || \
  sed -i 's|^includes = \[\]|includes = [\n  "ncaa14_analysis_functions.toml",\n]|' "$MANIFEST"

for round in $(seq 1 20); do
  cd "$PROJ" || exit 1
  LD_LIBRARY_PATH="$SDKBIN/lib" "$SDKBIN/bin/rexglue" codegen "$MANIFEST" >"$SP/cg.log" 2>&1
  rc=$?
  if [ $rc -eq 0 ]; then echo "round $round: CODEGEN CLEAN"; exit 0; fi
  n=$(command grep -ac 'target not in any function' "$SP/cg.log")
  NEW=$(command grep -ao '^  0x[0-9A-F]\{8\} from' "$SP/cg.log" | awk '{print $1}' | sort -u)
  if [ -z "$NEW" ]; then
    echo "round $round: failed with no resolvable targets"
    command grep -a -A8 'ANALYSIS ERRORS' "$SP/cg.log" | head -20
    exit 2
  fi
  added=0
  for a in $NEW; do
    command grep -q "^$a = { }" "$EXTRA" && continue
    echo "$a = { }" >> "$EXTRA"; added=$((added+1))
  done
  echo "round $round: $n unresolved, added $added new targets"
  [ $added -eq 0 ] && { echo "no progress - stuck"; exit 3; }
done
echo "hit max rounds"
exit 4
