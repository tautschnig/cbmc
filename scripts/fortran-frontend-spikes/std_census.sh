#!/usr/bin/env bash
# For one file, print the strictest gfortran -std level that accepts it:
#   corpus-file <TAB> level   (level: f95 f2003 f2008 f2018 f2023 legacy none)
# gfortran 14 has no -std=f77; FORTRAN 77 code using only standard
# features is accepted by -std=f95 unless it uses features deleted in
# Fortran 95 (PAUSE, ASSIGN, H editing, real DO variables, ...), in which
# case it lands in "legacy". Warnings (e.g. obsolescent features) do not
# count as rejection.
set -u
file=$1
case "${file##*.}" in f|for|ftn|f77) form=-ffixed-form ;; *) form=-ffree-form ;; esac
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; cd "$work"
for std in f95 f2003 f2008 f2018 f2023 legacy; do
  if timeout -k 5 60 gfortran-14 -fsyntax-only "-std=$std" "$form" "$file" >/dev/null 2>&1; then
    printf '%s\t%s\n' "$file" "$std"; exit 0
  fi
done
printf '%s\t%s\n' "$file" none
