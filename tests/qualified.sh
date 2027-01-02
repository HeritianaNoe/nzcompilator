#!/bin/sh
# Fully qualified names: two classes "User" in two packages.  usage: qualified.sh <nzc> <tests/qualified>
NZC="$1"
dir=$(mktemp -d) && cp -r "$2"/. "$dir" && cd "$dir" || exit 1
trap 'rm -rf "$dir"' EXIT
die() { echo "FAIL: $1"; cat log; exit 1; }
"$NZC" build main.nz -o app > log 2>&1 || die "build"
out=$(./app | tr -d '\r')
[ "$out" = "a b 7 a
org.a.user.User" ] || { echo "FAIL: got $out"; exit 1; }
printf 'package app;\nimport org.a.user;\nimport org.b.user;\nUser u = User();\n' > main.nz
"$NZC" build main.nz --check > log 2>&1 && die "ambiguous name accepted"
grep -q 'is ambiguous' log || die "no ambiguity message"
printf 'package app;\nimport org.a.user;\nimport org.b.user;\norg.b.user.User u = org.a.user.User();\n' > main.nz
"$NZC" build main.nz --check > log 2>&1 && die "different types assigned"
grep -q 'org.b.user.User' log || die "error does not show the full name"
echo ok
