#!/bin/sh
# usage: diagnostics_cli.sh <nzc>
nzc=$1
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT
cd "$dir" || exit 1
printf 'package app; foo();\nbar();\nbaz();\n' > main.nz
check() { # <expected number of errors> <options...>
    want=$1; shift
    "$nzc" --check main.nz "$@" >/dev/null 2>err.txt
    code=$?
    got=$(grep -c NZ0202 err.txt)
    [ "$code" = 1 ] && [ "$got" = "$want" ] || { echo "FAIL $*: exit=$code errors=$got"; cat err.txt; exit 1; }
}
check 1
check 2 --max-errors=2
check 3 --max-errors=0
check 3 --max-errors=0 --diagnostics=json
if grep -v '^{.*}$' err.txt; then echo "FAIL: non-JSON line on stderr"; exit 1; fi
