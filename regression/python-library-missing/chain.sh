#!/bin/sh
# Run cbmc ($1) as a copy in a fresh directory, without the Python model
# library next to it and with CBMC_PYTHON_LIBRARY unset, on the test's
# program (the last argument).
cbmc=$1
shift
eval "file=\${$#}"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cbmc-nolib.XXXXXX") || exit 1
mkdir -p "$tmp/bin"
cp "$cbmc" "$tmp/bin/cbmc"
unset CBMC_PYTHON_LIBRARY
"$tmp/bin/cbmc" "$@"
rc=$?
rm -rf "$tmp"
exit $rc
