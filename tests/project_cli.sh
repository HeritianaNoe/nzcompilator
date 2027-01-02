#!/bin/sh
# nzc create / build / run / clear on projects (build.json).   usage: project_cli.sh <nzc>
NZC="$1"
CLANG="${NZ_CLANG:-}"
if [ -z "$CLANG" ]; then
  for c in clang-18 clang; do command -v "$c" >/dev/null 2>&1 && CLANG="$c" && break; done
fi
[ -n "$CLANG" ] || { echo "no clang found: skipped"; exit 77; }
export NZ_CLANG="$CLANG"
TMP="${TMPDIR:-/tmp}/nz_project_$$"; mkdir -p "$TMP" || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
cd "$TMP" || exit 1
die() { echo "FAIL: $*"; cat log 2>/dev/null; exit 1; }
has() { tr -d '\r' < log | grep -qx "$1" || die "missing output: $1"; }

"$NZC" create hello > log 2>&1 || die create
"$NZC" run hello > log 2>&1 || die "run"
has "Hello from NZ language!"
[ -f hello/build/hello ] || [ -f hello/build/hello.exe ] || die "no binary in build/"
"$NZC" hello -o hello > log 2>&1 && die "command-less form accepted"
"$NZC" clear hello > log 2>&1 || die clear
[ -d hello/build ] && [ -z "$(ls -A hello/build)" ] || die "build/ not emptied"

# packages: same package without import, imported packages, run from inside the project
"$NZC" create app > log 2>&1 || die create
mkdir -p app/src/utils
printf 'package app;\nint somme(int a, int b){ return a + b; }\n' > app/src/a.nz
printf 'package app.utils;\nint mult(int a, int b){ return a * b; }\n' > app/src/utils/b.nz
printf 'package app;\nimport app.utils;\nwrite("{somme(2, 3)} {mult(2, 3)}");\n' > app/src/main.nz
cat > app/build.json <<'J'
{ "project": "app", "defaultPackage": "app",
  "packages": [ { "package": "app", "path": "a.nz", },
                { "package": "app.utils", "path": "utils/b.nz", }, ], }
J
(cd app && "$NZC" run > ../log 2>&1) || die "run inside project"
has "5 6"

# package names and package directories must match their declarations
printf 'package app.wrong;\nint mult(int a, int b){ return a * b; }\n' > app/src/utils/b.nz
(cd app && "$NZC" run > ../log 2>&1) && die "package declaration did not match directory"
grep -q 'does not match expected package' log || die "missing package declaration mismatch error"

# a file without a "package" line is an error
printf 'int mult(int a, int b){ return a * b; }\n' > app/src/utils/b.nz
(cd app && "$NZC" run > ../log 2>&1) && die "file without package declaration was accepted"
grep -q 'missing package declaration' log || die "missing package declaration error not shown"
printf 'package app.utils;\nint mult(int a, int b){ return a * b; }\n' > app/src/utils/b.nz
cat > app/build.json <<'J'
{ "project": "app", "defaultPackage": "app",
  "packages": [ { "package": "app", "path": "a.nz", },
                { "package": "app.utils", "path": "b.nz", }, ], }
J
(cd app && "$NZC" run > ../log 2>&1) && die "package path did not match directory"
grep -q 'must be stored under' log || die "missing package directory mismatch error"

# clear must never reach outside the build directory
for bad in '.' '..' 'src' 'src/out' '/tmp'; do
  printf '{ "project": "app", "build": "%s" }\n' "$bad" > app/build.json
  "$NZC" clear app > log 2>&1 && die "clear accepted build=$bad"
  [ -f app/src/main.nz ] || die "sources deleted"
done
echo ok
