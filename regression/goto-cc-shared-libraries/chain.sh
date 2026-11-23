#!/usr/bin/env bash

# Usage: chain.sh <goto-cc> <goto-gcc> <cbmc> <goto-instrument> <goto-analyzer>
#   [options] <script>
# Runs <script> (in the test directory) with the tools in the environment
# variables GOTO_CC, GOTO_GCC, CBMC, GOTO_INSTRUMENT and GOTO_ANALYZER, and
# passes [options] to it.

set -e

# The scripts change the directory, so make relative tool paths absolute.
absolute()
{
  case "$1" in
    /*) echo "$1" ;;
    *) echo "$PWD/$1" ;;
  esac
}

GOTO_CC=$(absolute "$1")
GOTO_GCC=$(absolute "$2")
CBMC=$(absolute "$3")
GOTO_INSTRUMENT=$(absolute "$4")
GOTO_ANALYZER=$(absolute "$5")
export GOTO_CC GOTO_GCC CBMC GOTO_INSTRUMENT GOTO_ANALYZER

script=${*:$#}
options=${*:6:$#-6}

# shellcheck disable=SC2086
exec bash "${script}" ${options}
