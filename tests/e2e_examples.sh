#!/bin/sh
export NZ_HEADLESS=1    # media tests must not need a sound card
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
  (cd "$dir" && "$out" >"$TMP/$ex.out" 2>"$TMP/$ex.err")      # keep stderr: it is essential when a target aborts
  rc=$?
  if [ -f "$dir/expected_exit.txt" ]; then
    # tolerate CRLF in expected_exit.txt (Windows checkouts)
    exp_rc="$(tr -d '\r' < "$dir/expected_exit.txt" | head -n1)"
    if [ "$rc" != "$exp_rc" ]; then
      echo "FAIL  $ex: exit code $rc (expected $exp_rc)"; cat "$TMP/$ex.err"; fail=1
    fi
  fi
  # Normalize CRLF on both sides: Windows-authored expected.txt files, and programs built on
  # Windows, whose C runtime writes "\n" to stdout as "\r\n" (text mode)
  tr -d '\r' < "$dir/expected.txt" > "$TMP/$ex.expected"
  tr -d '\r' < "$TMP/$ex.out" > "$TMP/$ex.actual"
  if diff -u "$TMP/$ex.expected" "$TMP/$ex.actual" >"$TMP/$ex.diff"; then echo "ok    $ex"
  else
    echo "FAIL  $ex: output differs"; cat "$TMP/$ex.diff"
    if [ -s "$TMP/$ex.err" ]; then echo "--- stderr ($ex) ---"; cat "$TMP/$ex.err"; fi
    fail=1
  fi
done
rm -rf "$TMP"
exit $fail
