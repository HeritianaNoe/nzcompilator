#!/usr/bin/env bash
# Build nz-ui-sdk-<os>-<arch>.zip. It holds one "sdk/" folder: unzip it next to bin/ (like toolchain/).
# Usage: scripts/package-ui-sdk.sh <name-suffix> [out-dir]     e.g. linux-x64, windows-x64, macos-universal
# CC / AR / CFLAGS select the toolchain (Windows: llvm-mingw, the one nzc links with).
set -euo pipefail
SUFFIX="${1:?usage: $0 <os-arch> [out-dir]}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "${2:-dist}"
OUT="$(cd "${2:-dist}" && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
SDK="$TMP/sdk"
mkdir -p "$SDK/include" "$SDK/lib"

cp -R "$ROOT/sdk/." "$SDK/"
cp "$ROOT"/bridge/include/*.h "$SDK/include/"

cd "$TMP"
# CFLAGS is split on purpose (several flags)
"${CC:-clang}" -std=gnu11 -O2 ${CFLAGS:-} -DNZ_ENABLE_UI=1 -I"$SDK/include" -c "$ROOT/bridge/src/nz_ui_common.c" -o nz_ui_common.o
if [ "$(uname)" = "Darwin" ]; then
  libtool -static -o "$SDK/lib/libnz_ui_bridge.a" nz_ui_common.o   # handles universal objects
else
  "${AR:-ar}" rcs "$SDK/lib/libnz_ui_bridge.a" nz_ui_common.o
fi

cmake -E tar cf "$OUT/nz-ui-sdk-$SUFFIX.zip" --format=zip sdk
echo "Created nz-ui-sdk-$SUFFIX.zip"
