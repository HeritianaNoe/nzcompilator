#!/usr/bin/env bash
# Run a compiled example and require the exit code in <example dir>/expected_exit.txt (default 0).
#   usage: run-example.sh <example dir> <program>
want=0
[ -f "$1/expected_exit.txt" ] && want="$(tr -dc '0-9' < "$1/expected_exit.txt")"
got=0
"$2" < /dev/null || got=$?
if [ "$got" -ne "$want" ]; then
  echo "run failed: $1 (exit $got, expected $want)" >&2
  exit 1
fi
