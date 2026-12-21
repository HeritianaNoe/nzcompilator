#!/bin/sh
# End-to-end check: compile and run examples, compare their standard output with expected.txt.
#   usage: e2e_examples.sh <nzc> <source dir> <example>...
# Skips (exit 77) when no clang is available, because nzc needs one to link the program.
NZC="$1"; SRC="$2"; shift 2
CLANG="${NZ_CLANG:-}"
if [ -z "$CLANG" ]; then
  for c in clang-18 clang; do command -v "$c" >/dev/null 2>&1 && CLANG="$c" && break; done
fi
[ -n "$CLANG" ] || { echo "no clang found: skipped"; exit 77; }
export NZ_CLANG="$CLANG"
TMP="${TMPDIR:-/tmp}/nz_e2e_$$"; mkdir -p "$TMP"
fail=0
for ex in "$@"; do
  dir="$SRC/examples/$ex"
  ex="$(basename "$ex")"; out="$TMP/$ex.bin"
  if ! (cd "$dir" && "$NZC" build main.nz -o "$out" >"$TMP/$ex.build.log" 2>&1); then
    echo "FAIL  $ex: build failed"; cat "$TMP/$ex.build.log"; fail=1; continue
  fi
  (cd "$dir" && "$out" >"$TMP/$ex.out" 2>/dev/null)      # the exit code may be non-zero on purpose
  if diff -u "$dir/expected.txt" "$TMP/$ex.out" >"$TMP/$ex.diff"; then echo "ok    $ex"
  else echo "FAIL  $ex: output differs"; cat "$TMP/$ex.diff"; fail=1; fi
done
rm -rf "$TMP"
exit $fail
