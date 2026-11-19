#!/bin/bash
# Houdini for the lock invariants that cbmc-go-helper -infer generates:
# runs cbmc --go-modular --go-infer until no candidate invariant fails,
# each round leaving out the candidates that failed (CBMC_GO_INFER_DROP),
# and prints each round's time and the last round's failures and kept
# candidates.
#
# Usage: go_infer_houdini.sh FILE.go [cbmc options...]
# CBMC (default: cbmc) is the cbmc binary; MEM (KiB, default 16000000)
# and TO (seconds, default 1700) bound each round's memory and time.

set -u
file=$1
shift
cbmc=${CBMC:-cbmc}
drop=$(mktemp)
trap 'rm -f "$drop"' EXIT
export CBMC_GO_INFER_DROP=$drop
for round in $(seq 1 20); do
  start=$(date +%s)
  out=$( (
    ulimit -v "${MEM:-16000000}"
    timeout "${TO:-1700}" "$cbmc" "$file" --go-modular --go-infer "$@"
  ) 2>&1)
  failed=$(echo "$out" |
    sed -n -E 's/.*candidate invariant: (.*): FAILURE$/\1/p' | sort -u)
  n=$(echo -n "$failed" | grep -c .)
  verdict=$(echo "$out" | grep -oE 'VERIFICATION [A-Z]+|CONVERSION ERROR' |
    head -1)
  echo "round $round: $(($(date +%s) - start)) s, $n candidates failed," \
    "${verdict:-no verdict}"
  if [ "$n" -eq 0 ]; then
    echo "$out" | grep -E ': FAILURE$'
    echo "kept candidates:"
    echo "$out" |
      sed -n -E 's/.*candidate invariant: (.*): SUCCESS$/  \1/p' | sort -u
    exit 0
  fi
  echo "$failed" >> "$drop"
done
echo "no fixed point after 20 rounds"
exit 1
