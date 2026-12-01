set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o libset.so ../lib.c
"$GOTO_ANALYZER" libset.so --perf-findings
"$GOTO_ANALYZER" libset.so --perf-findings --perf-no-visibility
