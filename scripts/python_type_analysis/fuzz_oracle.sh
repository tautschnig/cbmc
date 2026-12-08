#!/bin/bash
# Differential oracles for generated Python programs (plan section 16.3).
#
# usage: fuzz_oracle.sh [-j N] PROGRAM.py...
#
# For each program, which must run under CPython (scripts/python-fuzz
# semantic mode generates such programs):
#   1. the type analysis' predictions against CPython (check.py): a
#      violation is an analysis soundness bug;
#   2. CBMC without and with the analysis' annotations
#      (--python-type-annotations): different verdicts, or a failing
#      python-type-analysis property, mean an unsound annotation or a
#      check that only one representation has;
#   3. CBMC's verdict against CPython: VERIFICATION FAILED with only
#      Python assertions failing, on a program CPython runs to the end,
#      is a modelling bug (a false alarm, or with the negated assertion a
#      false proof).
# Prints one line per program and a summary; exits 1 when it found any.
#
# Environment: CBMC (default <repo>/build/bin/cbmc), CBMC_UNWIND (5),
# CBMC_TIMEOUT (60 s), MEM_KIB (4194304, per process).

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
CBMC=${CBMC:-$REPO/build/bin/cbmc}
UNWIND=${CBMC_UNWIND:-5}
TO=${CBMC_TIMEOUT:-60}
MEM=${MEM_KIB:-4194304}
JOBS=1
if [ "${1:-}" = "-j" ]; then JOBS=$2; shift 2; fi

one() {
  f=$1
  d=$(dirname "$f"); b=$(basename "$f" .py)
  chk=$( ( ulimit -v "$MEM"; timeout "$TO" python3 "$HERE/check.py" "$f" 2 2>&1 ) |
    tail -1 | python3 -c "
import json, sys
try:
    r = json.loads(sys.stdin.read())
    print(r.get('status', '?').split(':')[0], len(r.get('violations', [])))
except Exception:
    print('checker-error', 0)")
  ann=$(mktemp "${TMPDIR:-/tmp}/oracle-XXXXXX.json")
  ( ulimit -v "$MEM"; timeout "$TO" python3 "$HERE/tyan.py" --annotate "$ann" "$f" \
      > /dev/null 2>&1 ) || echo '{"files": {}}' > "$ann"
  out1=$( ( ulimit -v "$MEM"; cd "$d" && timeout "$TO" "$CBMC" "$b.py" --unwind "$UNWIND" 2>&1 ) )
  out2=$( ( ulimit -v "$MEM"; cd "$d" && timeout "$TO" "$CBMC" "$b.py" --unwind "$UNWIND" \
      --python-type-annotations "$ann" 2>&1 ) )
  rm -f "$ann"
  v1=$(echo "$out1" | grep -aoE '^VERIFICATION [A-Z]+|Invariant check failed' | head -1)
  v2=$(echo "$out2" | grep -aoE '^VERIFICATION [A-Z]+|Invariant check failed' | head -1)
  ta=$(echo "$out2" | grep -ac 'python-type-analysis.*FAILURE')
  # failures other than Python assertions (unwinding, model bounds) are
  # not a disagreement with CPython
  pa=$(echo "$out1" | grep -aE ': FAILURE$' | grep -c 'Python assertion')
  other=$(echo "$out1" | grep -aE ': FAILURE$' | grep -vc 'Python assertion')
  finding=""
  set -- $chk
  [ "$2" != "0" ] && finding="$finding analysis-unsound"
  [ "$v1" != "$v2" ] && finding="$finding verdict-differs"
  [ "$ta" != "0" ] && finding="$finding annotation-refuted"
  [ "$1" = "ok" ] && [ "$pa" != "0" ] && [ "$other" = "0" ] && \
    finding="$finding cbmc-vs-cpython"
  echo "$f|$1|${v1:-none}|${v2:-none}|${finding:- none}"
}
export -f one
export HERE CBMC UNWIND TO MEM

printf '%s\n' "$@" | xargs -P "$JOBS" -I{} bash -c 'one "$@"' _ {} > "${TMPDIR:-/tmp}/oracle-results.$$"
cat "${TMPDIR:-/tmp}/oracle-results.$$"
n=$(wc -l < "${TMPDIR:-/tmp}/oracle-results.$$")
found=$(grep -vc '| none$' "${TMPDIR:-/tmp}/oracle-results.$$")
rm -f "${TMPDIR:-/tmp}/oracle-results.$$"
echo "programs $n, with findings $found"
[ "$found" = "0" ]
