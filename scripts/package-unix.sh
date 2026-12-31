#!/usr/bin/env bash
# Build the per-OS release archive. Usage: scripts/package-unix.sh <os> <arch> <build-dir> [out-dir]
#   os   : linux | macos          arch : x64 | arm64
# Output: <out-dir>/nz-<os>-<arch>.zip (+ nzc-compiler-<os>-<arch>.zip, nzpkg-manager-<os>-<arch>.zip when present)
set -euo pipefail

if [ "$#" -lt 3 ]; then
  echo "Usage: $0 <os> <arch> <build-dir> [out-dir]" >&2
  exit 2
fi

OS="$1"
ARCH="$2"
BUILD="$3"
OUT="${4:-dist}"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$(cd "$BUILD" && pwd)"

VERSION="$(grep -m1 -oE 'VERSION [0-9]+\.[0-9]+\.[0-9]+' "$ROOT/CMakeLists.txt" | cut -d' ' -f2)"
if [ -z "$VERSION" ]; then
  echo "Could not determine version from CMakeLists.txt" >&2
  exit 1
fi

case "$OS" in
  linux)
    SHARED="so"
    PTHREAD_FLAG="-lpthread"
    ;;
  macos)
    SHARED="dylib"
    PTHREAD_FLAG=""
    ;;
  *)
    echo "bad os $OS (expected linux or macos)" >&2
    exit 2
    ;;
esac

case "$ARCH" in
  x64|arm64) ;;
  *)
    echo "bad arch $ARCH (expected x64 or arm64)" >&2
    exit 2
    ;;
esac

CC="${CC:-clang}"
NAME="nz-$OS-$ARCH"
TMP_ROOT="$(mktemp -d)"
STAGE="$TMP_ROOT/$NAME"
OBJ_DIR="$TMP_ROOT/obj"

cleanup() {
  rm -rf "$TMP_ROOT"
}
trap cleanup EXIT

mkdir -p "$STAGE"/{bin,include,runtime,lib,examples,docs,tests} "$STAGE"/libs/{release,debug}/{static,shared} "$OBJ_DIR"

# compiler + runtime sources (nzc compiles runtime on demand, found at ../runtime)
cp "$BUILD/nzc" "$STAGE/bin/"
# NZNative: nzc looks for the library next to itself and for the loader in ../runtime
cp "$BUILD/nznative/libnz_native.$SHARED" "$STAGE/bin/"
cp "$ROOT/runtime/nz_nznative_loader.c" "$STAGE/runtime/"
cp "$BUILD/libnz_libstd.$SHARED" "$STAGE/bin/"
for L in nzaudio nzsqlite nzvideo nzsecurity nzzip; do cp "$BUILD/lib$L.$SHARED" "$STAGE/bin/"; done
cp "$ROOT/runtime/nz_runtime.c" "$ROOT/runtime/nz_runtime.h" "$STAGE/runtime/"
cp "$ROOT/runtime/nz_runtime.h" "$STAGE/include/"
cp -R "$ROOT/lib/." "$STAGE/lib/"
cp -R "$ROOT/third_party" "$STAGE/"
GC_FLAGS=(-DNZ_GC -DLARGE_CONFIG -DGC_THREADS -DGC_BUILTIN_ATOMIC -DGC_NOT_DLL -I"$ROOT/third_party/bdwgc/include")
cp -R "$ROOT/examples/." "$STAGE/examples/"
cp "$ROOT/README.md" "$ROOT/CHANGELOG_AUDIT.md" "$STAGE/docs/" 2>/dev/null || true
if [ -d "$ROOT/docs" ]; then cp -R "$ROOT/docs/." "$STAGE/docs/"; fi
cp "$ROOT/nzc.json" "$STAGE/"

# libraries: static + shared, release + debug, built natively for THIS os/arch
for CFG in release debug; do
  if [ "$CFG" = "release" ]; then
    FLAGS="-O2"
  else
    FLAGS="-O0 -g"
  fi
  OBJ="$OBJ_DIR/nz_runtime_${CFG}.o"
  "$CC" $FLAGS -fPIC -D_GNU_SOURCE "${GC_FLAGS[@]}" -I"$ROOT/runtime" -c "$ROOT/runtime/nz_runtime.c" -o "$OBJ"
  "$CC" $FLAGS -w -fPIC -D_GNU_SOURCE "${GC_FLAGS[@]}" -c "$ROOT/third_party/bdwgc/extra/gc.c" -o "$OBJ_DIR/gc_${CFG}.o"
  ar rcs "$STAGE/libs/$CFG/static/libnz_runtime.a" "$OBJ" "$OBJ_DIR/gc_${CFG}.o"
  if [ -n "$PTHREAD_FLAG" ]; then
    "$CC" -shared $FLAGS -fPIC -D_GNU_SOURCE -I"$ROOT/runtime" "$ROOT/runtime/nz_runtime.c" \
      -o "$STAGE/libs/$CFG/shared/libnz_runtime.$SHARED" "$PTHREAD_FLAG"
  else
    "$CC" -shared $FLAGS -fPIC -D_GNU_SOURCE -I"$ROOT/runtime" "$ROOT/runtime/nz_runtime.c" \
      -o "$STAGE/libs/$CFG/shared/libnz_runtime.$SHARED"
  fi
done

# library tests: build and run the runtime test against the release static lib BEFORE packaging
cp "$ROOT/tests/test_runtime.c" "$STAGE/tests/"
TEST_BIN="$TMP_ROOT/test_runtime_bin"
"$CC" -O1 -UNDEBUG -D_GNU_SOURCE -I"$ROOT/runtime" "$STAGE/tests/test_runtime.c" "$ROOT/runtime/nz_runtime.c" \
  ${PTHREAD_FLAG:+"$PTHREAD_FLAG"} -lm -o "$TEST_BIN"
"$TEST_BIN"

cat > "$STAGE/install.sh" <<'EOS'
#!/usr/bin/env bash
set -euo pipefail
PREFIX="${1:-$HOME/.local/nz}"
HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$PREFIX"
cp -R "$HERE"/. "$PREFIX"/
echo "Installed to $PREFIX"
echo "Add to PATH:  export PATH=\"$PREFIX/bin:\$PATH\""
EOS

cat > "$STAGE/uninstall.sh" <<'EOS'
#!/usr/bin/env bash
set -euo pipefail
PREFIX="${1:-$HOME/.local/nz}"
[ -f "$PREFIX/manifest.json" ] || { echo "No NZ installation found in $PREFIX" >&2; exit 1; }
rm -rf "$PREFIX"
echo "Removed $PREFIX"
EOS

chmod +x "$STAGE/install.sh" "$STAGE/uninstall.sh" "$STAGE/bin/nzc"

CC_VER="$("$CC" --version | head -n 1)"

cat > "$STAGE/manifest.json" <<EOF2
{
  "name": "nz",
  "version": "$VERSION",
  "os": "$OS",
  "arch": "$ARCH",
  "llvm": "18",
  "builtWith": "$CC_VER",
  "components": {
    "compiler": "bin/nzc",
    "runtimeSource": "runtime/nz_runtime.c",
    "libraries": [
      "libs/release/static/libnz_runtime.a",
      "libs/release/shared/libnz_runtime.$SHARED",
      "libs/debug/static/libnz_runtime.a",
      "libs/debug/shared/libnz_runtime.$SHARED"
    ]
  },
  "dependencies": {
    "runtime": ["clang (system) or NZ_TOOLCHAIN"],
    "packageManager": "not included in this release"
  }
}
EOF2

mkdir -p "$OUT"
OUTABS="$(cd "$OUT" && pwd)"
( cd "$(dirname "$STAGE")" && zip -qr "$OUTABS/$NAME.zip" "$NAME" )
echo "Created $OUT/$NAME.zip"

# compiler-only archive (includes libs so manifest.json entries exist)
CNAME="nzc-compiler-$OS-$ARCH"
CSTAGE="$TMP_ROOT/$CNAME"
mkdir -p "$CSTAGE"/{bin,runtime,lib,libs}
cp -R "$STAGE/third_party" "$CSTAGE/"
cp "$STAGE/bin/nzc" "$STAGE/bin/libnz_native.$SHARED" "$STAGE/bin/libnz_libstd.$SHARED" "$CSTAGE/bin/"
cp "$STAGE/bin/"libnz{audio,sqlite,video}."$SHARED" "$CSTAGE/bin/"
cp "$STAGE/runtime/"* "$CSTAGE/runtime/"
cp -R "$STAGE/lib/." "$CSTAGE/lib/"
cp -R "$STAGE/libs/." "$CSTAGE/libs/"
cp "$STAGE/nzc.json" "$STAGE/manifest.json" "$STAGE/install.sh" "$STAGE/uninstall.sh" "$CSTAGE/"
( cd "$(dirname "$CSTAGE")" && zip -qr "$OUTABS/$CNAME.zip" "$CNAME" )
echo "Created $OUT/$CNAME.zip"