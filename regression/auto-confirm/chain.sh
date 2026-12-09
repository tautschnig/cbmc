#!/usr/bin/env bash
# chain.sh <goto-cc> <goto-instrument> <goto-harness> <cbmc> <options> main.c:
# compile main.c to a goto object file and run scripts/auto_confirm.py on it
set -e
goto_cc=$1
goto_instrument=$2
goto_harness=$3
cbmc=$4
shift 4
name=${*:$#}
args=${*:1:$#-1}
script="$(dirname "$0")/../../scripts/auto_confirm.py"
"$goto_cc" -c "$name" -o "${name%.c}.o"
rm -rf work
python3 "$script" --goto-cc "$goto_cc" --goto-instrument "$goto_instrument" \
  --goto-harness "$goto_harness" --cbmc "$cbmc" --work-dir work \
  --output work/result.json --summary $args "${name%.c}.o"
rm -rf work
