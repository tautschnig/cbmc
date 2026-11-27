#!/usr/bin/env bash

set -e

GC=$1
GI=$2
is_windows=$3

name=${*:$#}
name=${name%.c}

args=${*:4:$#-4}

rm -f "${name}.gb" "${name}.ari" "${name}.koat"
if [[ "${is_windows}" == "true" ]]; then
  "$GC" "${name}.c" "/Fe${name}.gb"
else
  "$GC" "${name}.c" -o "${name}.gb"
fi

set +e
"$GI" ${args} "${name}.gb"
status=$?
set -e

# print exported files, if any
for f in "${name}.ari" "${name}.koat"; do
  if [[ -e "$f" ]]; then
    echo "=== $f"
    cat "$f"
  fi
done

exit $status
