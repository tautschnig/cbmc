#!/usr/bin/env bash
# Run one tool on one Fortran file and print a TSV line:
#   tool <TAB> status <TAB> seconds <TAB> path <TAB> first error line
# status: ok | fail | timeout
# Usage: run_one.sh TOOL FILE
# Environment: LFORTRAN (lfortran binary), PYTHON (python with fparser),
# FLANG_HELPER (flang-standalone/flang_sema_helper).
# The file must already be preprocessed if it needed cpp; its suffix
# decides the source form (.f/.for/.ftn/.f77 = fixed, otherwise free).
set -u
tool=$1
file=$2
case "${file##*.}" in
  f|for|ftn|f77|F|FOR) form=fixed ;;
  *) form=free ;;
esac
HERE=$(cd "$(dirname "$0")" && pwd)
LF=${LFORTRAN:-$HOME/fortran-tools/lfortran-env/bin/lfortran}
PY=${PYTHON:-$HERE/../../.venv/bin/python}
HELPER=${FLANG_HELPER:-$HERE/flang-standalone/flang_sema_helper}
EVAL=$HERE
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

case "$tool:$form" in
  gfortran-sema:fixed)  cmd=(gfortran-14 -fsyntax-only -std=legacy -ffixed-form "$file") ;;
  gfortran-sema:free)   cmd=(gfortran-14 -fsyntax-only -std=legacy -ffree-form "$file") ;;
  flang-parse:fixed)    cmd=(flang-20 -fc1 -ffixed-form -fdebug-dump-parse-tree-no-sema "$file") ;;
  flang-parse:free)     cmd=(flang-20 -fc1 -ffree-form -fdebug-dump-parse-tree-no-sema "$file") ;;
  flang-sema:fixed)     cmd=(flang-20 -fc1 -ffixed-form -fsyntax-only "$file") ;;
  flang-sema:free)      cmd=(flang-20 -fc1 -ffree-form -fsyntax-only "$file") ;;
  lfortran-parse:fixed) cmd=("$LF" --fixed-form --show-ast --json --no-color "$file") ;;
  lfortran-parse:free)  cmd=("$LF" --show-ast --json --no-color "$file") ;;
  lfortran-sema:fixed)  cmd=("$LF" --fixed-form --std=legacy --implicit-typing --implicit-interface --show-asr --json --no-color "$file") ;;
  lfortran-sema:free)   cmd=("$LF" --implicit-typing --implicit-interface --show-asr --json --no-color "$file") ;;
  flang-helper:fixed)   cmd=("$HELPER" -fixed "$file") ;;
  flang-helper:free)    cmd=("$HELPER" -free "$file") ;;
  fparser-parse:*)      cmd=("$PY" "$EVAL/fparser_one.py" "$form" "$file") ;;
  *) echo "unknown tool $tool" >&2; exit 2 ;;
esac

start=$(date +%s.%N)
if [ "$tool" = flang-helper ]; then
  # Flang semantics can need several GiB on huge constants (plan 6.1).
  ( ulimit -v 4194304 && exec timeout -k 5 60 "${cmd[@]}" ) >out.txt 2>err.txt
else
  timeout -k 5 60 "${cmd[@]}" >out.txt 2>err.txt
fi
rc=$?
end=$(date +%s.%N)
secs=$(awk -v a="$start" -v b="$end" 'BEGIN{printf "%.2f", b-a}')
if [ $rc -eq 0 ]; then
  status=ok
  # flang -fc1 dump modes return 0 even with some errors; check stderr
  if grep -qE "error:" err.txt; then status=fail; fi
elif [ $rc -eq 124 ] || [ $rc -eq 137 ]; then
  status=timeout
else
  status=fail
fi
msg=""
if [ "$status" != ok ]; then
  msg=$(grep -m1 -iE "error|exception|not implemented|semantic|syntax" err.txt out.txt 2>/dev/null \
        | head -1 | cut -d: -f2- | tr '\t' ' ' | cut -c1-200)
fi
printf "%s\t%s\t%s\t%s\t%s\n" "$tool" "$status" "$secs" "$file" "$msg"
