#!/bin/sh
# Uncaught exceptions name the file and line.   usage: location.sh <nzc> <source dir>
NZC="$1"; SRC="$2"
CLANG="${NZ_CLANG:-}"
if [ -z "$CLANG" ]; then
  for c in clang-18 clang; do command -v "$c" >/dev/null 2>&1 && CLANG="$c" && break; done
fi
[ -n "$CLANG" ] || { echo "no clang found: skipped"; exit 77; }
export NZ_CLANG="$CLANG"
TMP="${TMPDIR:-/tmp}/nz_loc_$$"; mkdir -p "$TMP"
fail=0
check() {   # <name> <source> <expected "file:line">
  mkdir -p "$TMP/$1"; printf 'package app; %b' "$2" > "$TMP/$1/main.nz"
  (cd "$TMP/$1" && "$NZC" build main.nz -o app >build.log 2>&1) || { echo "FAIL  $1: build"; cat "$TMP/$1/build.log"; fail=1; return; }
  "$TMP/$1/app" >/dev/null 2>"$TMP/$1/err"
  if grep -q "at main.nz:$3\$" "$TMP/$1/err"; then echo "ok    $1"
  else echo "FAIL  $1: expected line $3"; cat "$TMP/$1/err"; fail=1; fi
}
# the line of the calling statement, not the last line of twice()
check call 'int[] a = [1];\nint twice(int x) {\n    int y = x * 2;\n    return y;\n}\nwrite("{twice(1) + a[7]}");\n' 6
check in_function 'int f(int d) {\n    return 10 / d;\n}\nwrite("{f(0)}");\n' 2
check loop_condition 'int[] a = [1];\nint i = 0;\nwhile (a[i] > 0) {\n    i = i + 1;\n}\n' 3
check after_finally 'int[] a = [1];\ntry {\n    write("{a[4]}");\n} finally {\n    write("bye");\n}\n' 3
check library 'import nz.collections;\nMap<int, int> m = Map<int, int>();\nwrite("{m.get(1)}");\n' 3
rm -rf "$TMP"
exit $fail
