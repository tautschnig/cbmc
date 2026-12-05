#!/usr/bin/env bash
# Run every tool mode on every file in $FORTRAN_EVAL/filelist.tsv in
# parallel and write $FORTRAN_EVAL/results.tsv
# (tool, status, seconds, file, message).
# Environment: FORTRAN_CORPUS (default ~/fortran-corpus), FORTRAN_EVAL
# (default $FORTRAN_CORPUS/eval), TOOLS (space-separated tool modes),
# JOBS (default 12). Run it inside a memory-limited scope; see README.md.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CORPUS=${FORTRAN_CORPUS:-$HOME/fortran-corpus}
EVAL=${FORTRAN_EVAL:-$CORPUS/eval}
TOOLS=${TOOLS:-"gfortran-sema flang-parse flang-sema flang-helper lfortran-parse lfortran-sema fparser-parse"}
JOBS=${JOBS:-12}
out=$EVAL/results.tsv
: > "$out"
cut -f3 "$EVAL/filelist.tsv" | while read -r f; do
  for t in $TOOLS; do printf '%s\t%s\n' "$t" "$f"; done
done | xargs -P "$JOBS" -d '\n' -n 1 \
  sh -c 'IFS="	"; set -- $1; "$0" "$1" "$2"' "$HERE/run_one.sh" >> "$out"
echo "done: $(wc -l < "$out") results"
