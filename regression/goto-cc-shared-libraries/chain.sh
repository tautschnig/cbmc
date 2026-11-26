#!/usr/bin/env bash

# Usage: chain.sh <goto-cc> <goto-gcc> <cbmc> <goto-instrument> <goto-analyzer>
#   <goto-harness> <goto-synthesizer> [options] <script>
# Runs <script> (in the test directory) with the tools in the environment
# variables GOTO_CC, GOTO_GCC, CBMC, GOTO_INSTRUMENT, GOTO_ANALYZER,
# GOTO_HARNESS and GOTO_SYNTHESIZER, and passes [options] to it.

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
GOTO_HARNESS=$(absolute "$6")
GOTO_SYNTHESIZER=$(absolute "$7")
export GOTO_CC GOTO_GCC CBMC GOTO_INSTRUMENT GOTO_ANALYZER GOTO_HARNESS \
  GOTO_SYNTHESIZER

script=${*:$#}
options=${*:8:$#-8}

# shellcheck disable=SC2086
exec bash "${script}" ${options}
