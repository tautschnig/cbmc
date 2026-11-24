#!/usr/bin/env bash

# Usage: chain.sh <goto-gcc> <cbmc> <goto-instrument> [options] <script>
# Runs <script> (in the test directory) with the tools in the environment
# variables GOTO_GCC, CBMC and GOTO_INSTRUMENT, and passes [options] to it.

set -e

# The scripts change the directory, so make relative tool paths absolute.
absolute()
{
  case "$1" in
    /*) echo "$1" ;;
    *) echo "$PWD/$1" ;;
  esac
}

GOTO_GCC=$(absolute "$1")
CBMC=$(absolute "$2")
GOTO_INSTRUMENT=$(absolute "$3")
export GOTO_GCC CBMC GOTO_INSTRUMENT

script=${*:$#}
options=${*:4:$#-4}

# shellcheck disable=SC2086
exec bash "${script}" ${options}
