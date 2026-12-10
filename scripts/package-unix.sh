#!/usr/bin/env bash
# Build the per-OS release archive.  Usage: scripts/package-unix.sh <os> <arch> <build-dir> [out-dir]
#   os   : linux | macos          arch : x64 | arm64
# Output: <out-dir>/nz-<os>-<arch>.zip   (+ nzc-compiler-<os>-<arch>.zip, nzpkg-manager-<os>-<arch>.zip when present)
set -euo pipefail
OS="$1"; ARCH="$2"; BUILD="$3"; OUT="${4:-dist}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(grep -m1 -oE 'VERSION [0-9]+\.[0-9]+\.[0-9]+' "$ROOT/CMakeLists.txt" | cut -d' ' -f2)"
case "$OS" in linux) SHARED=so ;; macos) SHARED=dylib ;; *) echo "bad os $OS" >&2; exit 2 ;; esac
CC="${CC:-clang}"
NAME="nz-$OS-$ARCH"
STAGE="$(mktemp -d)/$NAME"
mkdir -p "$STAGE"/{bin,include,runtime,lib,examples,docs,tests} "$STAGE"/libs/{release,debug}/{static,shared}

# compiler + runtime sources (nzc compiles runtime on demand, found at ../runtime)
cp "$BUILD/nzc" "$STAGE/bin/"
cp "$ROOT/runtime/nz_runtime.c" "$ROOT/runtime/nz_runtime.h" "$STAGE/runtime/"
cp "$ROOT/runtime/nz_runtime.h" "$STAGE/include/"
cp -R "$ROOT/lib/." "$STAGE/lib/"
cp -R "$ROOT/examples/." "$STAGE/examples/"
cp "$ROOT/README.md" "$ROOT/CHANGELOG_AUDIT.md" "$STAGE/docs/" 2>/dev/null || true
cp "$ROOT/nzc.json" "$STAGE/"

# libraries: static + shared, release + debug, built natively for THIS os/arch
for CFG in release debug; do
  if [ "$CFG" = release ]; then FLAGS="-O2"; else FLAGS="-O0 -g"; fi
  OBJ="$(mktemp -d)"
  "$CC" $FLAGS -fPIC -D_GNU_SOURCE -I"$ROOT/runtime" -c "$ROOT/runtime/nz_runtime.c" -o "$OBJ/nz_runtime.o"
  ar rcs "$STAGE/libs/$CFG/static/libnz_runtime.a" "$OBJ/nz_runtime.o"
  "$CC" -shared $FLAGS -fPIC -D_GNU_SOURCE -I"$ROOT/runtime" "$ROOT/runtime/nz_runtime.c" -o "$STAGE/libs/$CFG/shared/libnz_runtime.$SHARED" -lpthread
done

# library tests: build and run the runtime test against the release static lib BEFORE packaging
cp "$ROOT/tests/test_runtime.c" "$STAGE/tests/"
"$CC" -O1 -UNDEBUG -I"$ROOT/runtime" "$STAGE/tests/test_runtime.c" "$STAGE/libs/release/static/libnz_runtime.a" -lpthread -lm -o "$STAGE/tests/test_runtime_bin"
"$STAGE/tests/test_runtime_bin"
rm -f "$STAGE/tests/test_runtime_bin"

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

cat > "$STAGE/manifest.json" <<EOF2
{
  "name": "nz",
  "version": "$VERSION",
  "os": "$OS",
  "arch": "$ARCH",
  "llvm": "18",
  "builtWith": "$($CC --version | head -1)",
  "components": {
    "compiler": "bin/nzc",
    "runtimeSource": "runtime/nz_runtime.c",
    "libraries": ["libs/release/static/libnz_runtime.a", "libs/release/shared/libnz_runtime.$SHARED",
                  "libs/debug/static/libnz_runtime.a", "libs/debug/shared/libnz_runtime.$SHARED"]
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

# compiler-only archive: nzc + runtime sources + standard library (no libs/examples/tests)
CNAME="nzc-compiler-$OS-$ARCH"
CSTAGE="$(mktemp -d)/$CNAME"
mkdir -p "$CSTAGE"/{bin,runtime,lib}
cp "$STAGE/bin/nzc" "$CSTAGE/bin/"
cp "$STAGE/runtime/"* "$CSTAGE/runtime/"
cp -R "$STAGE/lib/." "$CSTAGE/lib/"
cp "$STAGE/nzc.json" "$STAGE/manifest.json" "$STAGE/install.sh" "$STAGE/uninstall.sh" "$CSTAGE/"
( cd "$(dirname "$CSTAGE")" && zip -qr "$OUTABS/$CNAME.zip" "$CNAME" )
echo "Created $OUT/$CNAME.zip"
