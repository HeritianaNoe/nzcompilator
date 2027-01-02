#!/bin/sh
# nzc must pass file names to clang as plain arguments, never through a shell.
#   usage: nzc_injection.sh <nzc>
NZC="$1"
CLANG="${NZ_CLANG:-}"
if [ -z "$CLANG" ]; then
  for c in clang-18 clang; do command -v "$c" >/dev/null 2>&1 && CLANG="$c" && break; done
fi
[ -n "$CLANG" ] || { echo "no clang found: skipped"; exit 77; }
export NZ_CLANG="$CLANG"
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT
cd "$TMP" || exit 1
echo 'package app; write("ok");' > main.nz
for out in 'a$(touch PWNED).bin' 'b`touch PWNED`.bin' 'c";touch PWNED;".bin' 'd e & f.bin'; do
  "$NZC" build main.nz -o "$out" > build.log 2>&1 || { echo "FAIL build: $out"; cat build.log; exit 1; }
  [ ! -e PWNED ] || { echo "FAIL: shell injection through -o $out"; exit 1; }
  [ -x "$out" ] && [ "$("./$out")" = "ok" ] || { echo "FAIL: missing or wrong executable $out"; exit 1; }
done
echo "ok"
