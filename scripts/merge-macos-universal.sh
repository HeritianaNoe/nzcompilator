#!/usr/bin/env bash
# Merge the x64 and arm64 macOS archives into one universal archive.
# Usage: scripts/merge-macos-universal.sh <dir-with-both-zips> [out-dir]
set -euo pipefail
IN="$(cd "$1" && pwd)"
mkdir -p "${2:-dist}"
OUT="$(cd "${2:-dist}" && pwd)"
LIPO="${LIPO:-lipo}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

for PREFIX in nz nzc-compiler; do
  X="$PREFIX-macos-x64"
  A="$PREFIX-macos-arm64"
  U="$PREFIX-macos-universal"
  unzip -q "$IN/$X.zip" -d "$TMP"
  unzip -q "$IN/$A.zip" -d "$TMP"
  cp -R "$TMP/$A" "$TMP/$U"
  for f in bin/nzc bin/libnz_native.dylib bin/libnz_libstd.dylib bin/libnz{audio,sqlite,video}.dylib libs/{release,debug}/static/libnz_runtime.a libs/{release,debug}/shared/libnz_runtime.dylib; do
    "$LIPO" -create "$TMP/$X/$f" "$TMP/$A/$f" -output "$TMP/$U/$f"
  done
  sed 's/"arch": "arm64"/"arch": "universal"/' "$TMP/$A/manifest.json" > "$TMP/$U/manifest.json"
  (cd "$TMP" && zip -qr "$OUT/$U.zip" "$U")
  echo "Created $OUT/$U.zip"
  rm -rf "$TMP/$X" "$TMP/$A" "$TMP/$U"
done
