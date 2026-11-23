#!/usr/bin/env bash

set -e

GC=$1
GI=$2
is_windows=$3

name=${*:$#}
name=${name%.c}

args=${*:4:$#-4}

rm -f "${name}.gb"
if [[ "${is_windows}" == "true" ]]; then
  "$GC" "${name}.c" "/Fe${name}.gb"
else
  "$GC" "${name}.c" -o "${name}.gb"
fi

"$GI" ${args} "${name}.gb"
